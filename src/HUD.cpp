#include "HUD.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include "Movement.h"
#include "Settings.h"

// HUD das cargas de movimento: pequenos segmentos logo abaixo da mira.
// Desenhado com Dear ImGui por cima da imagem final, no Present do swap chain. Não captura input.

namespace DM::HUD
{
	namespace
	{
		using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
		PresentFn g_origPresent = nullptr;

		bool                 g_imguiReady = false;
		bool                 g_failed = false;
		ID3D11Device*        g_device = nullptr;
		ID3D11DeviceContext* g_context = nullptr;

		float g_alpha = 0.f;
		float g_fullTimer = 0.f;
		std::chrono::steady_clock::time_point g_lastFrame{};

		bool InitImGui(IDXGISwapChain* a_swapChain)
		{
			if (FAILED(a_swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_device))) || !g_device) {
				return false;
			}
			g_device->GetImmediateContext(&g_context);
			IMGUI_CHECKVERSION();
			ImGui::CreateContext();
			auto& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
			if (!ImGui_ImplDX11_Init(g_device, g_context)) {
				return false;
			}
			SKSE::log::info("HUD: ImGui iniciado.");
			return true;
		}

		bool ShouldShow()
		{
			const auto& s = GetSettings();
			if (!s.enabled || !s.hudEnabled || s.maxCharges <= 0) {
				return false;
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->Is3DLoaded()) {
				return false;
			}
			auto ui = RE::UI::GetSingleton();
			if (!ui || ui->GameIsPaused() || !ui->IsShowingMenus()) {
				return false;
			}
			if (ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) || ui->IsMenuOpen(RE::MainMenu::MENU_NAME) ||
				ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME) || ui->IsMenuOpen(RE::RaceSexMenu::MENU_NAME)) {
				return false;
			}
			return Movement::GetCharges() >= 0.f;
		}

		ImU32 Col(int r, int g, int b, float a)
		{
			return IM_COL32(r, g, b, static_cast<int>(std::clamp(a, 0.f, 1.f) * 255.f));
		}

		void DrawPips(float a_w, float a_h, float a_alpha)
		{
			const auto& s = GetSettings();
			const int   n = Movement::GetMaxCharges();
			const float charges = std::clamp(Movement::GetCharges(), 0.f, static_cast<float>(n));

			const float k = (a_h / 1080.f) * s.hudScale;
			const float pipW = 26.f * k, pipH = 6.f * k, gap = 5.f * k, round = 2.f * k;
			const float total = n * pipW + (n - 1) * gap;
			const float x0 = a_w * 0.5f + s.hudOffsetX * k - total * 0.5f;
			const float y0 = a_h * 0.5f + s.hudOffsetY * k;
			const float op = s.hudOpacity * a_alpha;
			const bool  adv = Movement::IsAdvJumpWindow();  // janela do pulo avançado: azul

			auto dl = ImGui::GetForegroundDrawList();
			for (int i = 0; i < n; ++i) {
				const float  x = x0 + i * (pipW + gap);
				const ImVec2 p0{ x, y0 }, p1{ x + pipW, y0 + pipH };
				const float  fill = std::clamp(charges - static_cast<float>(i), 0.f, 1.f);

				// fundo + contorno
				dl->AddRectFilled(p0, p1, Col(10, 10, 12, 0.55f * op), round);
				if (fill >= 1.f) {
					dl->AddRectFilled(p0, p1, adv ? Col(70, 160, 255, op) : Col(240, 228, 196, op), round);
				} else if (fill > 0.f) {
					dl->AddRectFilled(p0, ImVec2{ x + pipW * fill, y0 + pipH }, adv ? Col(50, 110, 200, 0.9f * op) : Col(150, 142, 122, 0.85f * op), round);
				}
				dl->AddRect(p0, p1, adv ? Col(120, 200, 255, op) : Col(0, 0, 0, 0.6f * op), round, 0, std::max(1.f, k));
			}
		}

		void Render(IDXGISwapChain* a_swapChain)
		{
			if (g_failed) {
				return;
			}
			if (!g_imguiReady) {
				if (!InitImGui(a_swapChain)) {
					g_failed = true;
					SKSE::log::error("HUD: falha ao iniciar ImGui/D3D11; HUD desligado.");
					return;
				}
				g_imguiReady = true;
			}

			const auto now = std::chrono::steady_clock::now();
			float      dt = g_lastFrame.time_since_epoch().count() == 0 ? 1.f / 60.f : std::chrono::duration<float>(now - g_lastFrame).count();
			g_lastFrame = now;
			dt = std::clamp(dt, 1e-4f, 0.25f);

			// visibilidade + fade
			const auto& s = GetSettings();
			const bool  show = ShouldShow();
			float       target = 0.f;
			if (show) {
				const bool full = Movement::GetCharges() >= static_cast<float>(Movement::GetMaxCharges()) - 1e-3f;
				g_fullTimer = full ? g_fullTimer + dt : 0.f;
				target = (s.hudFadeWhenFull && g_fullTimer > s.hudFadeDelay && !Movement::IsAdvJumpWindow()) ? 0.f : 1.f;
			} else {
				g_fullTimer = 0.f;
			}
			if (!show) {
				g_alpha = 0.f;
			} else if (target > g_alpha) {
				g_alpha = std::min(target, g_alpha + dt * 10.f);
			} else {
				g_alpha = std::max(target, g_alpha - dt * 3.f);
			}
			if (g_alpha <= 0.001f) {
				return;
			}

			ID3D11Texture2D* backBuffer = nullptr;
			if (FAILED(a_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))) || !backBuffer) {
				return;
			}
			D3D11_TEXTURE2D_DESC desc{};
			backBuffer->GetDesc(&desc);
			ID3D11RenderTargetView* rtv = nullptr;
			const HRESULT           hr = g_device->CreateRenderTargetView(backBuffer, nullptr, &rtv);
			backBuffer->Release();
			if (FAILED(hr) || !rtv) {
				return;
			}

			auto& io = ImGui::GetIO();
			io.DisplaySize = ImVec2(static_cast<float>(desc.Width), static_cast<float>(desc.Height));
			io.DeltaTime = dt;

			ImGui_ImplDX11_NewFrame();
			ImGui::NewFrame();
			DrawPips(io.DisplaySize.x, io.DisplaySize.y, g_alpha);
			ImGui::Render();

			ID3D11RenderTargetView* oldRTV = nullptr;
			ID3D11DepthStencilView* oldDSV = nullptr;
			g_context->OMGetRenderTargets(1, &oldRTV, &oldDSV);
			g_context->OMSetRenderTargets(1, &rtv, nullptr);
			ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
			g_context->OMSetRenderTargets(1, &oldRTV, oldDSV);
			if (oldRTV) {
				oldRTV->Release();
			}
			if (oldDSV) {
				oldDSV->Release();
			}
			rtv->Release();
		}

		HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* a_this, UINT a_sync, UINT a_flags)
		{
			Render(a_this);
			return g_origPresent(a_this, a_sync, a_flags);
		}
	}

	void Install()
	{
		if (!GetSettings().hudEnabled || g_origPresent) {
			return;
		}
		auto renderer = RE::BSGraphics::Renderer::GetSingleton();
		if (!renderer) {
			SKSE::log::error("HUD: renderer indisponível.");
			return;
		}
		auto swapChain = reinterpret_cast<IDXGISwapChain*>(renderer->GetRuntimeData().renderWindows[0].swapChain);
		if (!swapChain) {
			SKSE::log::error("HUD: swap chain indisponível.");
			return;
		}
		auto  vtbl = *reinterpret_cast<std::uintptr_t**>(swapChain);
		DWORD oldProtect = 0;
		if (!VirtualProtect(&vtbl[8], sizeof(std::uintptr_t), PAGE_EXECUTE_READWRITE, &oldProtect)) {
			SKSE::log::error("HUD: VirtualProtect falhou.");
			return;
		}
		g_origPresent = reinterpret_cast<PresentFn>(vtbl[8]);  // IDXGISwapChain::Present
		vtbl[8] = reinterpret_cast<std::uintptr_t>(&PresentHook);
		VirtualProtect(&vtbl[8], sizeof(std::uintptr_t), oldProtect, &oldProtect);
		SKSE::log::info("HUD: hook no Present instalado.");
	}
}

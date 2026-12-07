#pragma once

// Todas as velocidades estão em unidades Havok por segundo (1 unidade Havok ~= 1 metro ~= 70 unidades do Skyrim).
// Os valores padrão vêm de DeadlockMovement.ini; estes são apenas os valores de reserva caso o INI não exista.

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
		int   directionSource = 0;  // 0 = câmera, 1 = para onde o personagem olha
		bool  disableWhenWeaponDrawn = false;
		bool  preventFallDamage = true;

		// [Keys]  (DirectInput scan codes; 0 = desativado)
		std::uint32_t dashKey = 0x2A;        // Left Shift
		std::uint32_t crouchKey = 0x1D;      // Left Ctrl
		std::uint32_t dashGamepad = 0;       // máscara XInput, 0 = desativado
		std::uint32_t crouchGamepad = 0;
		bool          crouchIsHold = true;      // agachar só enquanto a tecla estiver segurada (vanilla = alternar)
		bool          useJumpUserEvent = true;  // pulo usa o botão "Jump" do jogo (Espaço / A)

		// [Stamina]  (cargas estilo Deadlock)
		int   maxCharges = 3;
		float chargeRegenTime = 2.5f;   // segundos por carga
		bool  regenInAir = true;
		float skyrimStaminaCostPerCharge = 0.0f;
		bool  notifyOutOfCharges = false;

		// [Dash]
		float dashSpeed = 16.0f;
		float dashDuration = 0.20f;
		float dashExitSpeed = 9.0f;          // velocidade que sobra ao terminar o dash
		float airDashSpeed = 21.0f;         // dash no ar (mais rápido que no chão)
		float airDashDuration = 0.32f;      // duração do dash no ar (s)
		bool  noDashWhileCrouched = true;   // sem dash durante o slide ou agachado
		float airDashExitSpeed = 13.0f;     // velocidade que sobra no fim do dash aéreo
		float dashCooldown = 0.15f;
		float airDashVerticalSpeed = 0.0f;   // 0 = dash aéreo reto (sem cair durante o dash)
		int   maxAirDashes = 1;
		bool  dashWithoutInputGoesForward = true;
		float dashAnimLockTime = 0.5f;    // depois do dash, mantém a direção do dash por este tempo (a animação não puxa para a direção cardeal)

		// [DashJump]
		float dashJumpWindowStart = 0.35f;   // fração da duração do dash
		float dashJumpWindowEnd = 0.85f;
		float dashJumpHorizontalSpeed = 15.0f;
		float dashJumpVerticalSpeed = 6.0f;

		// pulo avançado: pular entre AdvJumpDelay e AdvJumpDelay+AdvJumpWindow s depois de um dash no chão
		bool  advJumpEnabled = true;
		float advJumpDelay = 0.30f;
		float advJumpWindow = 0.25f;
		float advJumpHorizontalSpeed = 21.0f;  // > dashSpeed
		float advJumpVerticalSpeed = 9.5f;     // > pulo normal

		// árvore de perks (DeadlockMovement.esp + Custom Skills Framework)
		float perkMastery2RegenMult = 1.5f;   // Stamina Mastery II: regen de cargas
		float perkMastery2SpeedMult = 1.25f;  // Stamina Mastery II: dash, pulo avançado, slide
		float perkKineticDuration = 10.f;     // Kinetic Dash: duração do buff (s)
		float perkKineticAnimMult = 1.3f;     // Kinetic Dash: velocidade das animações de ataque/magia
		float perkArcaneMagicka = 50.f;       // Arcane Surge: magia recuperada
		float perkFrostSurferSlideMult = 2.f;  // Frost Surfer: velocidade do slide no gelo
		float perkFrostPuddleDuration = 5.f;   // s que cada poça de gelo dura
		float perkFrostPuddleRadius = 170.f;   // raio (unidades) da poça
		float perkFrostSlideCapMult = 2.f;     // no gelo: teto do slide = SlideMaxSpeed x isto
		float perkFrostIceLinger = 0.6f;       // s que o bônus continua depois de sair do gelo
		float perkFrostRampUp = 0.15f;         // s para chegar ao bônus total
		float perkFrostRampDown = 0.4f;        // s para voltar ao normal
		float perkFrostPuddleInterval = 0.2f;  // s entre poças enquanto conjura
		float perkFrostPuddleRange = 900.f;    // alcance do raio do Frostbite até o chão
		std::string perkFrostPuddleModel = "";  // modelo extra opcional; a marca é a do próprio Frostbite
		float perkFrostPuddleScale = 1.f;
		int   perkDebugPoints = 0;            // DEBUG: garante esse número de pontos de perk ao carregar
		float earlyDashJumpMult = 0.6f;       // "jump-dash" fraco quando o pulo vem cedo demais
		float dashSlideWindow = 0.6f;         // segundos após o dash em que o Ctrl ainda vira slide

		// [Slide]
		float slideMinStartSpeed = 4.5f;      // velocidade mínima no chão para começar o slide (corrida vanilla ~5,2 m/s)
		float runSlideStartSpeed = 8.0f;      // velocidade inicial ao deslizar a partir da corrida
		float sprintSlideStartSpeed = 9.0f;   // velocidade inicial ao deslizar a partir do sprint
		float dashSlideSpeedMult = 0.95f;     // fração da velocidade do dash mantida no dash-slide
		float slideFriction = 3.0f;           // desaceleração constante (m/s²)
		float slideFrictionLinear = 0.35f;    // desaceleração proporcional à velocidade (1/s)
		float slideGravity = 13.0f;           // gravidade usada para acelerar em descidas
		float slideSlopeMult = 1.0f;
		float slideMaxSpeed = 22.0f;
		float slideEndSpeed = 1.0f;          // o slide dura até ficar quase parado (sem tempo fixo)
		float slideSteerDegPerSec = 70.0f;
		bool  slideEndsOnCrouchRelease = false;  // Skyrim usa agachar em modo "toggle" por padrão
		float slideJumpBoost = 1.0f;          // velocidade extra ao pular do slide
		float slideJumpMaxSpeed = 20.0f;

		// [Air]
		int   maxAirJumps = 1;
		bool  airJumpCostsCharge = true;
		float airJumpVerticalSpeed = 7.0f;
		float airJumpHorizontalSpeed = 7.5f;   // velocidade mínima na direção escolhida
		float airJumpMomentumKeep = 0.85f;
		float airGravity = 15.0f;
		float airControlAccel = 10.0f;
		float airDrag = 0.15f;                 // 1/s
		float airBaseSpeed = 7.0f;             // a direção no ar só acelera até aqui
		bool  landIntoSlideWhenCrouching = true;
		float groundMomentumDecay = 6.0f;      // m/s² ao aterrissar com velocidade alta sem slide

		// [HUD]  barra de cargas perto da mira
		bool  hudEnabled = true;
		float hudOffsetX = 0.0f;     // pixels a partir do centro da tela (a 1080p; escala com a resolução)
		float hudOffsetY = 48.0f;
		float hudScale = 1.0f;
		float hudOpacity = 0.9f;
		bool  hudFadeWhenFull = true;
		float hudFadeDelay = 1.5f;   // segundos com cargas cheias antes de sumir

		// [Animations]  eventos do behavior graph (vazio = nenhum)
		std::string dashEventForward;
		std::string dashEventBack;
		std::string dashEventLeft;
		std::string dashEventRight;
		std::string slideStartEvent;
		std::string slideEndEvent;
		std::string airJumpEvent;
		std::string dashCancelEvent;  // enviado quando um slide começa com a animação do dash ainda tocando (TK Dodge: TKDodgeStop)
		bool        dashAlwaysForwardAnim = true;  // usa sempre DashEventForward e vira o modelo para a direção do dash (omnidirecional)
		bool        faceMoveDirection = true;      // 3ª pessoa: vira o modelo para a direção do dash/slide (a câmera não gira)
		float       airDashAnimValue = 2.f;  // valor do mesmo actor value durante o dash aéreo (animação de mergulho no OAR); 0 = desligado
		float       airDashAnimTime = 0.45f; // por quanto tempo (s) a animação do dash aéreo fica, se ainda no ar
		float       slideAnimHoldTime = 0.75f;  // s após o início do slide em que a pose é congelada (antes do "levantar" da animação); 0 = sem
		bool        disableSkyParkourSlide = true;         // desliga o slide/rolamento próprio do SkyParkour (brigam com o nosso)
		bool        parkourSlideEnabled = true;            // fim de escalada (SkyParkour) segurando agachar para frente vira slide
		float       parkourSlideMinDot = 0.3f;             // quão 'para frente' a direção apertada precisa ser (cos do ângulo)
		std::string parkourVariable = "SkyParkourOngoing";  // variável de behavior que fica ligada durante a escalada
		bool        slideSheatheFists = true;   // desarmado com punhos levantados: guarda os punhos no slide
		bool        slideRedrawFists = true;    // ...e levanta de novo quando o slide termina
		int         slideActorValue = 77;  // índice do actor value que vira 1 durante o slide (77 = Variable10) para condições do OAR; -1 = desligado

		// [Slope] slide em rampa: a gravidade ao longo da rampa é somada (como vetor) à velocidade do slide
		bool  slideSlopeEnabled = true;
		float slideSlopeMinAngle = 15.f;        // graus; subidas mais suaves são ignoradas (não freiam)
		float slideSlopeDownhillMult = 1.35f;   // multiplica a aceleração quando a rampa é a favor
		float slideSlopeMinAngleDown = 5.f;     // graus; descidas a partir disso já aceleram o slide
		float slideSlopeGravity = 12.f;         // aceleração (u/s²) = isto * sin(ângulo)
		bool  slideSlopeNoFrictionDownhill = true;  // descendo no sentido do movimento: sem atrito do slide
		float slideSlopeMaxSpeed = 22.f;        // limite de velocidade do slide acelerado pela rampa
		float slideDownhillStartSpeed = 3.f;    // Ctrl numa descida a favor do movimento: o slide sempre sai, com pelo menos isto
		float slideDownhillMinDot = 0.3f;       // quanto a direção precisa apontar para baixo da rampa (cosseno)
		bool  stickEnabled = true;              // magnetismo ao chão no slide / dash no chão / momentum
		float stickMaxAngle = 75.f;             // graus; mais íngreme que isso não gruda
		float stickGraceTime = 0.25f;           // s depois de perder o chão em que ainda puxa de volta (lombadas)
		float stickDownSpeed = 6.f;             // velocidade para baixo (u/s) usada para grudar
		float stickProbeDist = 60.f;  // raycast: chão até essa distância (unidades) abaixo dos pés conta como 'grudar'
		bool  stickWhileWalking = true;   // magnetismo também andando normal (só descendo / plano)
		float stickWalkMaxUpVz = 0.1f;    // andando: se o jogo pede vz acima disso (subindo degrau/rampa), não gruda
		float stickGapMin = 4.f;      // vão (unidades) entre pés e chão que já faz puxar mesmo 'no chão'

		// [Effects] efeitos visuais (assets vanilla)
		bool          fxEnabled = true;
		std::uint32_t fxDashTrailShader = 0x0010F9A6;   // ShockPlayerCloakFXShader (recolorido) - dash e pulo duplo; 0 = sem
		std::string   fxDashTrailColor = "60,140,255";  // R,G,B aplicado ao shader do rastro do dash; vazio = cor original
		bool          fxDashBodyShader = false;         // shader no corpo durante o dash (além do rastro no mundo)
		bool          fxSlideBodyShader = false;        // shader no corpo durante o slide
		std::string   fxDashTrailModel = "Effects\\ImpactEffects\\FXGhostImpactBlue.nif";  // rastro no mundo: deixado para trás no caminho do dash
		std::string   fxDashTrailNode = "NPC Spine2 [Spn2]";
		float         fxDashTrailInterval = 0.03f;      // (não usado: o rastro agora é por distância)
		float         fxDashTrailSpacing = 8.f;         // distância (u) entre partículas do rastro; menor = mais contínuo
		float         fxTrailEmitAfterAir = 0.15f;       // idem, quando no ar
		float         fxTrailEmitAfter = 0.6f;          // s que o rastro continua sendo emitido depois do fim do dash/pulo
		float         fxTrailHeight = 90.f;             // altura (u) usada se o osso do peito não for encontrado
		float         fxDashTrailScale = 0.7f;
		float         fxTrailLinger = 0.4f;             // s que o rastro continua depois do fim
		float         fxAirJumpTrailTime = 0.3f;        // s de rastro ligado no pulo duplo
		std::uint32_t fxSlideTrailShader = 0x0010FDF9;  // SteamFXShader (cinza) - slide; 0 = sem
		float         fxSlideTrailLinger = 0.4f;
		std::string   fxSlideTrailModel = "Effects\\FXdustBurstTiny.nif";  // rastro cinza no peito durante o slide; vazio = sem
		float         fxSlideTrailSpacing = 12.f;
		float         fxSlideTrailScale = 0.7f;
		std::string   fxSlideTrailColor = "150,150,150";  // R,G,B das partículas do rastro do slide; vazio = cor original
		bool          fxSlideTrailNoVertexColor = false;   // ignora a cor por vértice das partículas (mais cinza, perde o fade)
		std::string   fxDustModel = "Effects\\FXdustBurstTiny.nif";  // poeira nos pés no slide
		float         fxDustInterval = 0.08f;           // s entre baforadas de poeira; 0 = sem
		float         fxDustScale = 0.8f;
		std::string   fxAirJumpPuffModel = "Effects\\FXdustBurstSm.nif";  // nuvem nos pés no pulo duplo
		float         fxAirJumpPuffScale = 1.0f;
		std::string   fxAirJumpPuffModel2 = "Magic\\ShoutAreaExplosionSmall01.nif";  // anel de vento; vazio = sem
		float         fxAirJumpPuffScale2 = 0.25f;
		float         fxParticleLifetime = 2.0f;
		void Load(const std::filesystem::path& a_path);
	};

	Settings& GetSettings();
}

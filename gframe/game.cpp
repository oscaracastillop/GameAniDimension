#include <sstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif
#include <fstream>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <chrono>
#include <random>
#include <condition_variable>
#include <mutex>
#include <nlohmann/json.hpp>
#include <irrlicht.h>
#include <curl/curl.h>
#include "client_updater.h"
#include "game_config.h"
#include "repo_manager.h"
#include "image_downloader.h"
#include "config.h"
#include "game.h"
#include "server_lobby.h"
#include "sound_manager.h"
#include "image_manager.h"
#include "data_manager.h"
#include "deck_manager.h"
#include "dllinterface.h"
#include "replay.h"
#include "materials.h"
#include "duelclient.h"
#include "netserver.h"
#include "replay_mode.h"
#include "single_mode.h"
#include "CGUICustomCheckBox/CGUICustomCheckBox.h"
#include "CGUICustomTable/CGUICustomTable.h"
#include "CGUICustomTabControl/CGUICustomTabControl.h"
#include "CGUISkinSystem/CGUISkinSystem.h"
#include "CGUICustomContextMenu/CGUICustomContextMenu.h"
#include "CGUICustomContextMenu/CGUICustomMenu.h"
#include "CGUICustomText/CGUICustomText.h"
#include "CGUIFileSelectListBox/CGUIFileSelectListBox.h"
#include "CProgressBar/CProgressBar.h"
#include "ResizeablePanel/ResizeablePanel.h"
#include "CGUITTFont/CGUITTFont.h"
#include "CGUIImageButton/CGUIImageButton.h"
#include "logging.h"
#include "utils_gui.h"
#include "custom_skin_enum.h"
#include "joystick_wrapper.h"
#include "CGUIWindowedTabControl/CGUIWindowedTabControl.h"
#include "file_stream.h"
#include "porting.h"
#include "fmt.h"

#if EDOPRO_ANDROID || EDOPRO_IOS
#include "CGUICustomComboBox/CGUICustomComboBox.h"
#define DispatchQueue() porting::dispatchQueuedMessages()
#else
#define DispatchQueue() ((void)0)
#endif
#define EnableMaterial2D(enable) driver->enableMaterial2D(enable)

#if IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9
#define ClearZBuffer(driver) do {driver->clearBuffers(irr::video::ECBF_DEPTH);} while(0)
#else
#define ClearZBuffer(driver) do {driver->clearZBuffer();} while(0)
#endif

constexpr int CARD_IMG_WRAPPER_H_PADDING = 10;
constexpr int CARD_IMG_WRAPPER_V_PADDING = 9;
constexpr int CARD_IMG_WRAPPER_WIDTH = CARD_IMG_WIDTH + CARD_IMG_WRAPPER_H_PADDING * 2;
constexpr int CARD_IMG_WRAPPER_HEIGHT = CARD_IMG_HEIGHT + CARD_IMG_WRAPPER_V_PADDING * 2;
constexpr float CARD_IMG_WRAPPER_ASPECT_RATIO = ((float)CARD_IMG_WRAPPER_WIDTH) / ((float)CARD_IMG_WRAPPER_HEIGHT);

uint16_t PRO_VERSION = 0x1354;

namespace {
template<typename T>
inline T AlignElementWithParent(T elem) {
	elem->setAlignment(irr::gui::EGUIA_SCALE, irr::gui::EGUIA_SCALE, irr::gui::EGUIA_SCALE, irr::gui::EGUIA_SCALE);
	return elem;
}
}

namespace ygo {
static nlohmann::json FetchAdventureApi(const std::string& endpoint, const std::string& authToken);

#if EDOPRO_ANDROID || EDOPRO_IOS
#define AddComboBox(env, ...) irr::gui::CGUICustomComboBox::addCustomComboBox(env, __VA_ARGS__)
#else
#define AddComboBox(env, ...) env->addComboBox(__VA_ARGS__)
#endif

static inline epro::path_string NoSkinLabel() {
	return Utils::ToPathString(gDataManager->GetSysString(2065));
}

Game::~Game() {
	if(guiFont)
		guiFont->drop();
	if(textFont)
		textFont->drop();
	if(cardInfoFont)
		cardInfoFont->drop();
	if(adventureSelectFont)
		adventureSelectFont->drop();
	if(roomSelectFont)
		roomSelectFont->drop();
	if(numFont)
		numFont->drop();
	if(adFont)
		adFont->drop();
	if(lpcFont)
		lpcFont->drop();
	if(filesystem)
		filesystem->drop();
	if(skinSystem)
		delete skinSystem;
}

void Game::Initialize() {
	dpi_scale = gGameConfig->dpi_scale;
	duel_param = gGameConfig->lastDuelParam;
	LoadSpanishCardTextsAsync();
	if(!device)
		device = GUIUtils::CreateDevice(gGameConfig);
#if !EDOPRO_ANDROID && !EDOPRO_IOS
	device->enableDragDrop(true, [](irr::core::vector2di pos, bool isFile) ->bool {
		if(isFile) {
			if(mainGame->dInfo.isInDuel || mainGame->dInfo.isInLobby || mainGame->is_siding
			   || mainGame->wRoomListPlaceholder->isVisible() || mainGame->wLanWindow->isVisible()
			   || mainGame->wCreateHost->isVisible() || mainGame->wHostPrepare->isVisible())
				return false;
			else
				return true;
		} else {
			auto elem = mainGame->env->getRootGUIElement()->getElementFromPoint(pos);
			if(elem && elem != mainGame->env->getRootGUIElement()) {
				if(elem->hasType(irr::gui::EGUIET_EDIT_BOX) && elem->isEnabled())
					return true;
				return false;
			}
			irr::core::vector2di convpos = mainGame->Resize(pos.X, pos.Y, true);
			auto x = convpos.X;
			auto y = convpos.Y;
			if(mainGame->is_building && !mainGame->is_siding) {
				if(x >= 314 && x <= 794) {
					if((y >= 164 && y <= 435) || (y >= 466 && y <= 530) || (y >= 564 && y <= 628))
						return true;
				}
			}
		}
		return false;
	});
#endif
#if IRRLICHT_VERSION_MAJOR == 1 && IRRLICHT_VERSION_MINOR == 9
	device->toggleTouchEventMouseTranslation(true, 15 * dpi_scale);
#endif
	filesystem = device->getFileSystem();
	filesystem->grab();
	skinSystem = new CGUISkinSystem(epro::format(EPRO_TEXT("{}/skin"), Utils::GetWorkingDirectory()).data(), device.get());
	if(!skinSystem)
		throw std::runtime_error("Couldn't create skin system");
	linePatternGL = 0x0f0f;
	menuHandler.prev_sel = -1;
	driver = device->getVideoDriver();
	driver->getMaterial2D().TextureLayer[0].BilinearFilter = true;
	driver->getMaterial2D().TextureLayer[0].TrilinearFilter = true;
	driver->getMaterial2D().TextureLayer[0].AnisotropicFilter = 4;
	driver->getMaterial2D().AntiAliasing = irr::video::EAAM_FULL_BASIC;
	imageManager.SetDevice(device.get());
	imageManager.Initial();
	RefreshAiDecks();
	if(!discord.Initialize())
		gGameConfig->discordIntegration = false;
	if(gGameConfig->discordIntegration)
		discord.UpdatePresence(DiscordWrapper::INITIALIZE);
	PopulateResourcesDirectories();
	env = device->getGUIEnvironment();
	env->getRootGUIElement()->setRelativePosition({ {}, {(irr::s32)(1024 * dpi_scale), (irr::s32)(640 * dpi_scale) } });
	auto textfont = gGameConfig->textfont;
	textfont.size = Scale(textfont.size);
	auto fallbackFonts = gGameConfig->fallbackFonts;
	for(auto& font : fallbackFonts)
		font.size = Scale(font.size);
	guiFont = irr::gui::CGUITTFont::createTTFont(env, textfont, fallbackFonts);
	if(!guiFont)
		throw std::runtime_error("Failed to load text font");
	textFont = guiFont;
	textFont->grab();
	GameConfig::TextFont numfont{ gGameConfig->numfont, (uint8_t)Scale(16) };
	numFont = irr::gui::CGUITTFont::createTTFont(env, numfont, fallbackFonts);
	numfont.size = Scale(12);
	adFont = irr::gui::CGUITTFont::createTTFont(env, numfont, fallbackFonts);
	numfont.size = Scale(48);
	lpcFont = irr::gui::CGUITTFont::createTTFont(env, numfont, fallbackFonts);
	{
		auto ltFont = textfont;
		ltFont.size = Scale(24);
		loginTitleFont = irr::gui::CGUITTFont::createTTFont(env, ltFont, fallbackFonts);
		auto luFont = textfont;
		luFont.size = Scale(18);
		loginUiFont = irr::gui::CGUITTFont::createTTFont(env, luFont, fallbackFonts);
		auto lbFont = textfont;
		lbFont.size = Scale(17);
		loginBtnFont = irr::gui::CGUITTFont::createTTFont(env, lbFont, fallbackFonts);
		auto ldFont = textfont;
		ldFont.size = Scale(14);
		loginDescFont = irr::gui::CGUITTFont::createTTFont(env, ldFont, fallbackFonts);
		auto liFont = textfont;
		liFont.font = EPRO_TEXT("fonts/italic.ttf");
		liFont.size = Scale(15);
		loginLogItalicFont = irr::gui::CGUITTFont::createTTFont(env, liFont, fallbackFonts);
		if(!loginLogItalicFont) {
			auto fallbackLi = textfont;
			fallbackLi.size = Scale(15);
			loginLogItalicFont = irr::gui::CGUITTFont::createTTFont(env, fallbackLi, fallbackFonts);
		}
		auto lTimeFont = textfont;
		lTimeFont.size = Scale(12);
		loginLogTimeFont = irr::gui::CGUITTFont::createTTFont(env, lTimeFont, fallbackFonts);
		auto lctFont = textfont;
		lctFont.size = Scale(15);
		loginCardTitleFont = irr::gui::CGUITTFont::createTTFont(env, lctFont, fallbackFonts);
		auto lcdFont = textfont;
		lcdFont.size = Scale(13);
		loginCardDescFont = irr::gui::CGUITTFont::createTTFont(env, lcdFont, fallbackFonts);
#if EDOPRO_ANDROID
		auto cif = textfont;
		cif.size = Scale(gGameConfig->textfont.size + 2);
		cardInfoFont = irr::gui::CGUITTFont::createTTFont(env, cif, fallbackFonts);
#endif
		auto asf = textfont;
		asf.size = Scale(gGameConfig->textfont.size);
		adventureSelectFont = irr::gui::CGUITTFont::createTTFont(env, asf, fallbackFonts);
		auto rsf = textfont;
#if EDOPRO_ANDROID
		rsf.size = Scale(gGameConfig->textfont.size + 2);
#else
		rsf.size = Scale(gGameConfig->textfont.size + 1);
#endif
		roomSelectFont = irr::gui::CGUITTFont::createTTFont(env, rsf, fallbackFonts);
	}
	if(!numFont || !adFont || !lpcFont)
		throw std::runtime_error("Failed to load numbers font");
	if(!ApplySkin(gGameConfig->skin, false, true)) {
		gGameConfig->skin = NoSkinLabel();
		ApplySkin(gGameConfig->skin, false, true);
	}
	smgr = device->getSceneManager();
	wCommitsLog = env->addWindow(Scale(0, 0, 500 + 10, 400 + 35 + 35), false, gDataManager->GetSysString(1209).data());
	defaultStrings.emplace_back(wCommitsLog, 1209);
	wCommitsLog->setVisible(false);
	wCommitsLog->getCloseButton()->setEnabled(false);
	wCommitsLog->getCloseButton()->setVisible(false);
	stCommitLog = irr::gui::CGUICustomText::addCustomText(L"", false, env, wCommitsLog, -1, Scale(5, 30, 505, 430));
	stCommitLog->setWordWrap(true);
	((irr::gui::CGUICustomText*)stCommitLog)->enableScrollBar();
	btnCommitLogExit = env->addButton(Scale(215, 435, 285, 460), wCommitsLog, BUTTON_REPO_CHANGELOG_EXIT, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnCommitLogExit, 1211);
	chkCommitLogExpand = env->addCheckBox(false, Scale(295, 435, 500, 460), wCommitsLog, BUTTON_REPO_CHANGELOG_EXPAND, gDataManager->GetSysString(1447).data());
	defaultStrings.emplace_back(chkCommitLogExpand, 1447);
	mTopMenu = irr::gui::CGUICustomMenu::addCustomMenu(env);
	mTopMenu->setVisible(false);
	mRepositoriesInfo = mTopMenu->getSubMenu(mTopMenu->addItem(gDataManager->GetSysString(2045).data(), 1, true, true));
	mAbout = mTopMenu->getSubMenu(mTopMenu->addItem(gDataManager->GetSysString(1970).data(), 2, true, true));
	wAbout = env->addWindow(Scale(0, 0, 450, 700), false, L"", mAbout);
	wAbout->getCloseButton()->setVisible(false);
	wAbout->setDraggable(false);
	wAbout->setDrawTitlebar(false);
	wAbout->setDrawBackground(false);
	stAbout = irr::gui::CGUICustomText::addCustomText(L"Project Ignis: EDOPro\n"
											L"The bleeding-edge automatic duel simulator\n"
											L"\n"
											L"Copyright (C) 2020-2025 Edoardo Lolletti (edo9300) and others\n"
											L"Card scripts and supporting resources by Project Ignis.\n"
											L"https://github.com/edo9300/edopro\n"
											L"https://github.com/edo9300/ygopro-core\n"
											L"https://github.com/ProjectIgnis/CardScripts\n"
											L"https://github.com/ProjectIgnis/BabelCDB\n"
											L"https://github.com/ProjectIgnis/windbot\n"
											L"Software components licensed under the GNU AGPLv3 or later. See LICENSE for more details.\n"
											L"Supporting resources and app icon are distributed under separate licenses in their subfolders.\n"
											L"\n"
											L"Project Ignis:\n"
											L"ahtelel, Cybercatman, Dragon3989, DyXel, edo9300, EerieCode,"
											L"Finn, Gideon, Hatter, Icematoro, Larry126, Naim, pyrQ, Sanct,"
											L"senpaizuri, Steeldarkeagel, TheRazgriz, WolfOfWolves, Yamato, YoshiDuels\n"
											L"\n"
											L"Default background and icon: LogicalNonsense\n"
											L"Default fields: Icematoro\n"
											L"\n"
											L"Forked from Fluorohydride's YGOPro, maintainer mercury233.\n"
											L"Yu-Gi-Oh! is a trademark of Shueisha and Konami.\n"
											L"This project is not affiliated with or endorsed by Shueisha or Konami.", false, env, wAbout, -1, Scale(10, 10, 440, 690));
	((irr::gui::CGUICustomText*)stAbout)->enableScrollBar();
	((irr::gui::CGUICustomText*)stAbout)->setWordWrap(true);
	((irr::gui::CGUICustomContextMenu*)mAbout)->addItem(wAbout, -1);
	wAbout->setRelativePosition(irr::core::recti(0, 0, std::min(Scale(450), stAbout->getTextWidth() + Scale(20)), std::min(stAbout->getTextHeight() + Scale(20), Scale(700))));
	mVersion = mTopMenu->getSubMenu(mTopMenu->addItem(gDataManager->GetSysString(2040).data(), 3, true, true));
	wVersion = env->addWindow(Scale(0, 0, 300, 135), false, L"", mVersion);
	wVersion->getCloseButton()->setVisible(false);
	wVersion->setDraggable(false);
	wVersion->setDrawTitlebar(false);
	wVersion->setDrawBackground(false);
	stVersion = env->addStaticText(EDOPRO_VERSION_STRING, Scale(10, 10, 290, 35), false, false, wVersion);
	int titleWidth = stVersion->getTextWidth();
	stVersion->setRelativePosition(irr::core::recti(Scale(10), Scale(10), titleWidth + Scale(10), Scale(35)));
	stCoreVersion = env->addStaticText(L"", Scale(10, 40, 500, 65), false, false, wVersion);
	stExpectedCoreVersion = env->addStaticText(
		GetLocalizedExpectedCore().data(),
		Scale(10, 70, 290, 95), false, true, wVersion);
	stCompatVersion = env->addStaticText(
		GetLocalizedCompatVersion().data(),
		Scale(10, 100, 290, 125), false, true, wVersion);
	((irr::gui::CGUICustomContextMenu*)mVersion)->addItem(wVersion, -1);
	// Dedicated full-screen Main Menu Lobby
	int mainMenuWidth = std::max(280, static_cast<int>(titleWidth / dpi_scale + 15));
	mainMenuLeftX = 510 - mainMenuWidth / 2;
	mainMenuRightX = 510 + mainMenuWidth / 2;
	int offset = 0;
	wMainMenu = env->addStaticText(L"", irr::core::recti(0, 0, 1024, 640), false, false, 0, -1, false);
	wMainMenu->setVisible(false);
	imgMainMenuBg = env->addImage(irr::core::recti(0, 0, 1024, 640), wMainMenu);
	imgMainMenuBg->setScaleImage(true);
	if(auto lobyTex = driver->getTexture("textures/bg_loby.png"))
		imgMainMenuBg->setImage(lobyTex);

	auto makeSolidTex = [&](const char* texName, irr::u32 argb) -> irr::video::ITexture* {
		auto* tex = driver->addTexture(irr::core::dimension2du(2, 2), texName, irr::video::ECF_A8R8G8B8);
		if(tex) {
			if(auto* px = static_cast<irr::u32*>(tex->lock())) {
				px[0] = px[1] = px[2] = px[3] = argb;
				tex->unlock();
			}
		}
		return tex;
	};
	tFlatBtnTrans = makeSolidTex("ani_flat_trans", 0x00000000);
	tFlatBtnCyan = makeSolidTex("ani_flat_cyan", 0xFF0284C7);
	tFlatBtnDark = makeSolidTex("ani_flat_dark", 0xD00F172A);
	tFlatBtnBlue = makeSolidTex("ani_flat_blue", 0xDE0E2A5E);
	tFlatBtnLocked = makeSolidTex("ani_flat_locked", 0xAA0F1420);

	// Right Side (3 Neon-bordered Cards + Top-Right Status + 3 Custom Action Buttons)
	stServerStatusLine = env->addStaticText(L"\u25CF EN L\u00CDNEA   \u2022   ... ms   \u2022   ... conectados", irr::core::recti(0, 0, 380, 22), false, false, wMainMenu);
	stServerStatusLine->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	stServerStatusLine->setTextAlignment(irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_CENTER);

	auto texBtnMenuTop = driver->getTexture("textures/btn_menu_top.png");
	auto texBaseAvatar = driver->getTexture("textures/base_avatar.png");
	auto texRegalo = driver->getTexture("textures/regalo.png");

	wLobbyBonusCard = env->addStaticText(L"", irr::core::recti(0, 0, 380, 116), false, false, wMainMenu, -1, true);
	wLobbyBonusCard->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
	wLobbyBonusCard->setVisible(false);

	stLobbyBonusHeader = env->addStaticText(L"TUS BONOS ACTIVOS", irr::core::recti(0, 0, 340, 20), false, false, wLobbyBonusCard);
	stLobbyBonusHeader->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
	if(loginUiFont) stLobbyBonusHeader->setOverrideFont(loginUiFont);
	{
		const wchar_t* bInit[4] = {
			L"Avatar: EXP +0.0%   SS +0.0%   Luck +0.0%",
			L"Clan: EXP +0.0%   SS +0.0%   Luck +0.0%",
			L"Medallas: EXP +0.0%   SS +0.0%   Luck +0.0%",
			L"Vip: EXP +0.0%   SS +0.0%   Luck +0.0%"
		};
		for(int bi = 0; bi < 4; ++bi) {
			stLobbyBonusVals[bi] = env->addStaticText(bInit[bi], irr::core::recti(0, 0, 360, 20), false, false, wLobbyBonusCard);
			stLobbyBonusVals[bi]->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
			if(loginDescFont) stLobbyBonusVals[bi]->setOverrideFont(loginDescFont);
		}
	}
	stLobbyClanMedals = nullptr;

	wLobbyTop3Card = env->addStaticText(L"", irr::core::recti(0, 0, 380, 100), false, false, wMainMenu, -1, true);
	wLobbyTop3Card->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
	wLobbyTop3Card->setVisible(false);

	stLobbyTop3Header = env->addStaticText(L"TOP 3 DUELISTAS", irr::core::recti(0, 0, 340, 20), false, false, wLobbyTop3Card);
	stLobbyTop3Header->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
	if(loginUiFont) stLobbyTop3Header->setOverrideFont(loginUiFont);
	for(int ti = 0; ti < 3; ++ti) {
		stTop3Line[ti] = env->addStaticText(L"", irr::core::recti(0, 0, 350, 20), false, false, wLobbyTop3Card);
		stTop3Line[ti]->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
		if(loginDescFont) stTop3Line[ti]->setOverrideFont(loginDescFont);
	}

	wLobbyEventCard = env->addStaticText(L"", irr::core::recti(0, 0, 380, 74), false, false, wMainMenu, -1, true);
	wLobbyEventCard->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
	wLobbyEventCard->setVisible(false);

	stLobbyEventHeader = env->addStaticText(L"EVENTOS", irr::core::recti(0, 0, 340, 20), false, false, wLobbyEventCard);
	stLobbyEventHeader->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginUiFont) stLobbyEventHeader->setOverrideFont(loginUiFont);

	stLobbyPuzzleEvent = env->addStaticText(L"Rompecabezas: Cargando...", irr::core::recti(0, 0, 360, 20), false, false, wLobbyEventCard);
	stLobbyPuzzleEvent->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stLobbyPuzzleEvent->setOverrideFont(loginDescFont);

	stLobbyOrbesEvent = env->addStaticText(L"Orbes: Pr\u00F3ximamente", irr::core::recti(0, 0, 360, 20), false, false, wLobbyEventCard);
	stLobbyOrbesEvent->setOverrideColor(irr::video::SColor(255, 203, 213, 225));
	if(loginDescFont) stLobbyOrbesEvent->setOverrideFont(loginDescFont);

	stLobbyMailboxStatus = nullptr;

	wLobbyActivityCard = env->addStaticText(L"", irr::core::recti(0, 0, 380, 70), false, false, wMainMenu, -1, true);
	wLobbyActivityCard->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
	wLobbyActivityCard->setVisible(false);

	stLobbyActivityHeader = env->addStaticText(L"LOGS", irr::core::recti(0, 0, 340, 20), false, false, wLobbyActivityCard);
	stLobbyActivityHeader->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginUiFont) stLobbyActivityHeader->setOverrideFont(loginUiFont);

	for(int li = 0; li < 3; ++li) {
		stLobbyLogText[li] = env->addStaticText(L"", irr::core::recti(0, 0, 300, 20), false, false, wLobbyActivityCard);
		stLobbyLogText[li]->setOverrideColor(irr::video::SColor(255, 230, 238, 248));
		stLobbyLogText[li]->setWordWrap(true);
		stLobbyLogText[li]->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT);
		if(loginLogItalicFont) stLobbyLogText[li]->setOverrideFont(loginLogItalicFont);

		stLobbyLogTime[li] = env->addStaticText(L"", irr::core::recti(0, 0, 80, 20), false, false, wLobbyActivityCard);
		stLobbyLogTime[li]->setOverrideColor(irr::video::SColor(200, 150, 180, 200));
		stLobbyLogTime[li]->setTextAlignment(irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_UPPERLEFT);
		if(loginLogTimeFont) stLobbyLogTime[li]->setOverrideFont(loginLogTimeFont);
	}
	stLobbyActivityText = nullptr;

	// Action Buttons (Tienda, Eventos, Deck + Duelo Rapido) flat dark square with neon outline
	auto applyBtnStyle = [&](irr::gui::IGUIButton* b, const wchar_t* label) {
		if(!b) return;
		if(label) b->setText(label);
		b->setImage(tFlatBtnDark);
		b->setPressedImage(tFlatBtnDark);
		b->setScaleImage(true);
		b->setUseAlphaChannel(true);
		b->setDrawBorder(false);
		if(loginCardDescFont) b->setOverrideFont(loginCardDescFont);
		else if(loginUiFont) b->setOverrideFont(loginUiFont);
	};

	btnLobbyStore = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_STORE_OPEN, L"Tienda");
	applyBtnStyle(btnLobbyStore, L"Tienda");

	btnLobbyEvents = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_NAV_EVENTOS, L"Eventos");
	applyBtnStyle(btnLobbyEvents, L"Eventos");

	btnLobbyDeck = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_DECK_EDIT, L"Deck");
	applyBtnStyle(btnLobbyDeck, L"Deck");

	btnLobbyUnlimitedDeck = env->addButton(irr::core::recti(0, 0, 130, 36), wMainMenu, BUTTON_DECK_UNLIMITED_EDIT, L"Deck Sin L\u00EDmite");
	applyBtnStyle(btnLobbyUnlimitedDeck, L"Deck Sin L\u00EDmite");
	btnLobbyUnlimitedDeck->setVisible(false);

	btnLobbyQuickDuel = env->addButton(irr::core::recti(0, 0, 140, 44), wMainMenu, BUTTON_QUICK_DUEL, L"Duelo R\u00E1pido");
	applyBtnStyle(btnLobbyQuickDuel, L"Duelo R\u00E1pido");

	btnLobbyReplays = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_NAV_REPLAYS, L"Repeticiones");
	applyBtnStyle(btnLobbyReplays, L"Repeticiones");

	btnLobbyTutorials = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_NAV_TUTORIALES, L"Ranking");
	applyBtnStyle(btnLobbyTutorials, L"Ranking");
	btnLobbySettings = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_SHOW_SETTINGS, L"Ajustes");
	applyBtnStyle(btnLobbySettings, L"Ajustes");
	btnLobbyLogs = env->addButton(irr::core::recti(0, 0, 100, 36), wMainMenu, BUTTON_LOBBY_LOGS, L"Logs");
	applyBtnStyle(btnLobbyLogs, L"Logs");

	// Left: Avatar Base Pedestal (Created BEFORE Avatar so Avatar renders ON TOP of it!)
	stLobbyWelcomeTitle = env->addStaticText(L"BIENVENIDO AL MULTIVERSO", irr::core::recti(0, 0, 450, 34), false, false, wMainMenu);
	stLobbyWelcomeTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stLobbyWelcomeTitle->setOverrideFont(loginTitleFont);

	imgLobbyAvatarBase = env->addImage(irr::core::recti(0, 0, 220, 114), wMainMenu, -1, 0, true);
	imgLobbyAvatarBase->setScaleImage(true);
	imgLobbyAvatarBase->setUseAlphaChannel(true);
	if(texBaseAvatar) {
		imgLobbyAvatarBase->setImage(texBaseAvatar);
	} else {
		imgLobbyAvatarBase->setVisible(false);
	}

	wLobbyAvatarPanel = env->addStaticText(L"", irr::core::recti(0, 0, 260, 400), false, false, wMainMenu, -1, false);
	wLobbyAvatarPanel->setDrawBackground(false);
	wLobbyAvatarPanel->setDrawBorder(false);
	imgLobbyAvatarBg = env->addImage(irr::core::recti(0, 0, 260, 358), wLobbyAvatarPanel, -1, 0, true);
	imgLobbyAvatarBg->setScaleImage(true);
	imgLobbyAvatarBg->setUseAlphaChannel(true);
	imgLobbyAvatarBg->setColor(irr::video::SColor(0, 255, 255, 255));
	{
		irr::video::ITexture* avBgTex = driver->getTexture("textures/loby_avatar.png");
		if(!avBgTex) avBgTex = driver->getTexture("textures/lobby_avatar.png");
		if(!avBgTex) avBgTex = driver->getTexture("textures/loby_avatar.jpg");
		if(avBgTex) {
			imgLobbyAvatarBg->setImage(avBgTex);
		} else {
			imgLobbyAvatarBg->setVisible(false);
		}
	}
	wLobbyLogsModal = env->addStaticText(L"", irr::core::recti(0, 0, 720, 420), false, false, 0, -1, true);
	wLobbyLogsModal->setBackgroundColor(irr::video::SColor(255, 10, 16, 32));
	wLobbyLogsModal->setVisible(false);
	stLobbyLogsTitle = env->addStaticText(L"REGISTRO DE ACTIVIDAD RECIENTE", irr::core::recti(20, 14, 700, 44), false, false, wLobbyLogsModal);
	stLobbyLogsTitle->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stLobbyLogsTitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	lstLobbyLogs = env->addListBox(irr::core::recti(20, 52, 700, 356), wLobbyLogsModal, -1, true);
	lstLobbyLogs->setItemHeight(Scale(30));
	btnLobbyLogsClose = env->addButton(irr::core::recti(290, 366, 430, 404), wLobbyLogsModal, BUTTON_LOBBY_LOGS_CLOSE, L"Cerrar");
	applyBtnStyle(btnLobbyLogsClose, L"Cerrar");
	wLobbyBannerPanel = env->addStaticText(L"", irr::core::recti(0, 0, 640, 400), false, false, wMainMenu, -1, false);
	wLobbyBannerPanel->setBackgroundColor(irr::video::SColor(0, 0, 0, 0));
	imgLobbyBanner = env->addImage(irr::core::recti(2, 2, 638, 398), wLobbyBannerPanel, -1, 0, true);
	imgLobbyBanner->setScaleImage(true);
	lobbyBannerTextures.clear();
	{
		if(auto t = driver->getTexture("textures/lobby_banner.png")) { lobbyBannerTextures.push_back(t); }
		else if(auto t2 = driver->getTexture("textures/lobby_banner.jpg")) { lobbyBannerTextures.push_back(t2); }
	}
	btnLobbyBannerPrev = env->addButton(irr::core::recti(0, 0, 32, 48), wLobbyBannerPanel, BUTTON_LOBBY_BANNER_PREV, L"<");
	btnLobbyBannerNext = env->addButton(irr::core::recti(0, 0, 32, 48), wLobbyBannerPanel, BUTTON_LOBBY_BANNER_NEXT, L">");
	for(auto* cb : { btnLobbyBannerPrev, btnLobbyBannerNext }) {
		cb->setImage(tFlatBtnDark);
		cb->setPressedImage(tFlatBtnDark);
		cb->setScaleImage(true);
		cb->setUseAlphaChannel(true);
		cb->setDrawBorder(false);
		cb->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginUiFont) cb->setOverrideFont(loginUiFont);
	}
	stLobbyBannerDots = env->addStaticText(L"", irr::core::recti(0, 0, 140, 22), false, false, wLobbyBannerPanel);
	stLobbyBannerDots->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stLobbyBannerDots->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardDescFont) stLobbyBannerDots->setOverrideFont(loginCardDescFont);
	SetLobbyBannerIndex(0);
	imgLobbyAvatar = env->addImage(irr::core::recti(0, 0, 220, 300), wLobbyAvatarPanel, -1, 0, true);
	imgLobbyAvatar->setScaleImage(true);
	imgLobbyAvatar->setUseAlphaChannel(true);
	imgLobbyAvatar->setColor(irr::video::SColor(0, 255, 255, 255));
	if(auto defAv = LoadAvatarTexture("AVA-001.png"))
		imgLobbyAvatar->setImage(defAv);

	imgLobbyPendingGift = env->addImage(irr::core::recti(0, 0, 24, 24), wMainMenu, -1, 0, true);
	imgLobbyPendingGift->setScaleImage(true);
	imgLobbyPendingGift->setUseAlphaChannel(true);
	imgLobbyPendingGift->setVisible(false);
	if(texRegalo) imgLobbyPendingGift->setImage(texRegalo);

	// Center-Left Player Stats Panel
	wLobbyPlayerCard = env->addStaticText(L"", irr::core::recti(0, 0, 240, 300), false, false, wMainMenu, -1, true);
	wLobbyPlayerCard->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
	wLobbyPlayerCard->setVisible(false);

	stLobbyPlayerName = env->addStaticText(L"Duelista", irr::core::recti(0, 0, 240, 32), false, false, wLobbyAvatarPanel, -1, true);
	stLobbyPlayerName->setBackgroundColor(irr::video::SColor(225, 10, 16, 32));
	stLobbyPlayerName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stLobbyPlayerName->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(guiFont) stLobbyPlayerName->setOverrideFont(guiFont);

	stLobbyPlayerLevel = env->addStaticText(L"Nivel 1", irr::core::recti(0, 0, 220, 32), false, false, wLobbyAvatarPanel, -1, true);
	stLobbyPlayerLevel->setBackgroundColor(irr::video::SColor(225, 10, 16, 32));
	stLobbyPlayerLevel->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stLobbyPlayerLevel->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
	if(guiFont) stLobbyPlayerLevel->setOverrideFont(guiFont);

	stLobbyExpTrack = env->addStaticText(L"", irr::core::recti(0, 0, 220, 10), false, false, wLobbyPlayerCard, -1, true);
	stLobbyExpTrack->setBackgroundColor(irr::video::SColor(200, 15, 23, 42));

	stLobbyExpText = env->addStaticText(L"EXP: 0 / 100 (0%)", irr::core::recti(0, 0, 240, 18), false, false, wLobbyPlayerCard);
	stLobbyExpText->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stLobbyExpText->setOverrideFont(loginDescFont);

	stLobbyPvpStats = env->addStaticText(L"PvP: 0.0% WR (0 duelos)", irr::core::recti(0, 0, 240, 20), false, false, wLobbyPlayerCard);
	stLobbyPvpStats->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stLobbyPvpStats->setOverrideFont(loginDescFont);

	stLobbyNpcStats = env->addStaticText(L"NPC: 0.0% WR (0 duelos)", irr::core::recti(0, 0, 240, 20), false, false, wLobbyPlayerCard);
	stLobbyNpcStats->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stLobbyNpcStats->setOverrideFont(loginDescFont);

	stLobbyStarShips = env->addStaticText(L"0 SS", irr::core::recti(0, 0, 240, 22), false, false, wLobbyPlayerCard);
	stLobbyStarShips->setVisible(false);

	stLobbyCristales = env->addStaticText(L"0 CD", irr::core::recti(0, 0, 240, 22), false, false, wLobbyPlayerCard);
	stLobbyCristales->setVisible(false);

	stLobbyMedallasCount = env->addStaticText(L"Medallas: 0 / 81", irr::core::recti(0, 0, 240, 20), false, false, wLobbyPlayerCard);
	stLobbyMedallasCount->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stLobbyMedallasCount->setOverrideFont(loginDescFont);

	stLobbyClanName = env->addStaticText(L"Clan: Sin Clan", irr::core::recti(0, 0, 240, 20), false, false, wLobbyPlayerCard);
	stLobbyClanName->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stLobbyClanName->setOverrideFont(loginDescFont);

	stLobbyAvatarPendingGift = env->addStaticText(L"", irr::core::recti(0, 0, 260, 20), false, false, wMainMenu);
	stLobbyAvatarPendingGift->setOverrideColor(irr::video::SColor(255, 251, 191, 36));

	imgLobbyVip = env->addImage(irr::core::recti(0, 0, 46, 52), wLobbyPlayerCard, -1, 0, true);
	imgLobbyVip->setScaleImage(true);
	imgLobbyVip->setUseAlphaChannel(true);
	imgLobbyVip->setVisible(false);

	imgLobbyMedal = env->addImage(irr::core::recti(0, 0, 64, 64), wMainMenu, -1, 0, true);
	imgLobbyMedal->setScaleImage(true);
	imgLobbyMedal->setUseAlphaChannel(true);
	imgLobbyMedal->setVisible(false);
	stLobbyMedalTitle = env->addStaticText(L"", irr::core::recti(0, 0, 180, 22), false, true, wMainMenu);
	stLobbyMedalTitle->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stLobbyMedalTitle->setVisible(false);

	// Bottom 4 Feature Cards (matching web home bottom section)
	const wchar_t* featTitles[4] = {
		L"Avatares Coleccionables",
		L"Tienda & Potenciadores",
		L"Cartas & Buz\u00F3n",
		L"Eventos & Medallas"
	};
	const wchar_t* featDescs[4] = {
		L"Equipa personajes con bonos de EXP, StarShips y Luck tras cada victoria.",
		L"Lleva tu avatar activo hasta 300% EXP, 300% SS y 100% Luck.",
		L"Consigue cartas y sobres en la web; todo llega al Buz\u00F3n de tu cuenta.",
		L"Rompecabezas mensuales del 1 al 28 y medallas de 81 NPCs en Leyenda."
	};
	const irr::video::SColor featAccent[4] = {
		irr::video::SColor(255, 56, 189, 248),
		irr::video::SColor(255, 52, 211, 153),
		irr::video::SColor(255, 192, 132, 252),
		irr::video::SColor(255, 251, 191, 36)
	};
	for(int fi = 0; fi < 4; ++fi) {
		wFeatureCards[fi] = env->addStaticText(L"", irr::core::recti(0, 0, 220, 96), false, false, wMainMenu, -1, true);
		wFeatureCards[fi]->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
		wFeatureCards[fi]->setVisible(false);
		stFeatureTitles[fi] = env->addStaticText(featTitles[fi], irr::core::recti(0, 0, 200, 22), false, false, wFeatureCards[fi]);
		stFeatureTitles[fi]->setOverrideColor(featAccent[fi]);
		stFeatureDescs[fi] = env->addStaticText(featDescs[fi], irr::core::recti(0, 0, 200, 62), false, true, wFeatureCards[fi]);
		stFeatureDescs[fi]->setWordWrap(true);
		stFeatureDescs[fi]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	}

	btnOnlineMode = env->addButton(Scale(700, 120, 980, 170), wMainMenu, BUTTON_ONLINE_MULTIPLAYER, gDataManager->GetSysString(2042).data());
	defaultStrings.emplace_back(btnOnlineMode, 2042);
	btnAdventureMode = env->addButton(Scale(700, 185, 980, 235), wMainMenu, BUTTON_ADVENTURE_MODE, L"Modo Aventura");
	btnStoreMode = env->addButton(Scale(0, 0, 10, 10), wMainMenu, BUTTON_STORE_OPEN, L"Tienda");
	btnStoreMode->setVisible(false);
	btnStoreMode->setEnabled(false);
	btnProfileMode = env->addButton(Scale(0, 0, 10, 10), wMainMenu, BUTTON_PROFILE_OPEN, L"Perfil Jugador");
	btnProfileMode->setVisible(false);
	btnProfileMode->setEnabled(false);
	btnMailboxMode = env->addButton(Scale(0, 0, 10, 10), wMainMenu, BUTTON_MAILBOX_OPEN, L"Buzon");
	btnMailboxMode->setVisible(false);
	btnMailboxMode->setEnabled(false);
	btnSingleMode = env->addButton(Scale(0, 0, 10, 10), wMainMenu, BUTTON_SINGLE_MODE, gDataManager->GetSysString(1201).data());
	btnSingleMode->setVisible(false);
	btnSingleMode->setEnabled(false);
	btnReplayMode = env->addButton(Scale(700, 250, 980, 300), wMainMenu, BUTTON_REPLAY_MODE, gDataManager->GetSysString(1202).data());
	defaultStrings.emplace_back(btnReplayMode, 1202);
	btnDeckEdit = env->addButton(Scale(700, 315, 980, 365), wMainMenu, BUTTON_DECK_EDIT, gDataManager->GetSysString(1204).data());
	defaultStrings.emplace_back(btnDeckEdit, 1204);
	btnModeExit = env->addButton(Scale(700, 380, 980, 430), wMainMenu, BUTTON_MODE_EXIT, gDataManager->GetSysString(1210).data());
	defaultStrings.emplace_back(btnModeExit, 1210);
	btnModeExit->setVisible(false);
	btnOnlineMode->setVisible(false);
	btnAdventureMode->setVisible(false);
	btnReplayMode->setVisible(false);
	btnDeckEdit->setVisible(false);

	// Dedicated Top Navigation Bar (flat web-style links + logo_ani.png)
	wTopNavBar = env->addStaticText(L"", irr::core::recti(0, 0, 1024, 48), false, false, 0, -1, true);
	wTopNavBar->setBackgroundColor(irr::video::SColor(245, 8, 12, 24));
	wTopNavBar->setVisible(false);
	pnlTopNavBorder = env->addStaticText(L"", irr::core::recti(0, 46, 1024, 48), false, false, wTopNavBar, -1, true);
	pnlTopNavBorder->setBackgroundColor(irr::video::SColor(180, 30, 58, 108));
	imgTopNavLogo = env->addImage(irr::core::recti(14, 9, 44, 39), wTopNavBar, -1, 0, true);
	imgTopNavLogo->setScaleImage(true);
	if(auto navLogoTex = driver->getTexture("textures/logo_ani.png"))
		imgTopNavLogo->setImage(navLogoTex);
	stTopNavBrand = env->addStaticText(L"ANI DIMENSION", irr::core::recti(50, 0, 194, 48), false, false, wTopNavBar);
	stTopNavBrand->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	stTopNavBrand->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
	if(loginUiFont) stTopNavBrand->setOverrideFont(loginUiFont);
	{
		const wchar_t* navLabels[5] = {
			L"Lobby", L"Perfil", L"Duelos", L"Aventura", L"Salir"
		};
		const int navIds[5] = {
			BUTTON_NAV_INICIO, BUTTON_NAV_PERFIL, BUTTON_NAV_DUELOS,
			BUTTON_NAV_AVENTURA, BUTTON_NAV_SALIR
		};
		for(int ni = 0; ni < 5; ++ni) {
			btnNavItems[ni] = env->addButton(irr::core::recti(0, 0, 96, 30), wTopNavBar, navIds[ni], navLabels[ni]);
			btnNavItems[ni]->setImage(tFlatBtnTrans);
			btnNavItems[ni]->setPressedImage(tFlatBtnTrans);
			btnNavItems[ni]->setScaleImage(true);
			btnNavItems[ni]->setUseAlphaChannel(true);
			btnNavItems[ni]->setDrawBorder(false);
			if(loginBtnFont) btnNavItems[ni]->setOverrideFont(loginBtnFont);
		}
		btnNavItems[5] = nullptr;
		btnNavItems[6] = nullptr;
		btnNavItems[7] = nullptr;

		imgTopNavSS = nullptr;
		stTopNavSS = env->addStaticText(L"0 SS", irr::core::recti(0, 0, 110, 32), false, false, wTopNavBar);
		stTopNavSS->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stTopNavSS->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		if(loginUiFont) stTopNavSS->setOverrideFont(loginUiFont);

		imgTopNavCD = nullptr;
		stTopNavCD = env->addStaticText(L"0 CD", irr::core::recti(0, 0, 110, 32), false, false, wTopNavBar);
		stTopNavCD->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stTopNavCD->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
		if(loginUiFont) stTopNavCD->setOverrideFont(loginUiFont);
	}
	// Dedicated full-screen Login interface
	wLogin = env->addStaticText(L"", irr::core::recti(0, 0, 1024, 640), false, false, 0, -1, false);
	imgLoginBg = env->addImage(irr::core::recti(0, 0, 1024, 640), wLogin);
	imgLoginBg->setScaleImage(true);
	if(auto bgTex = driver->getTexture("textures/bg_login.png"))
		imgLoginBg->setImage(bgTex);

	imgLoginDragonLeft = env->addImage(irr::core::recti(0, 0, 320, 320), wLogin);
	imgLoginDragonLeft->setUseAlphaChannel(true);
	imgLoginDragonLeft->setScaleImage(true);
	imgLoginDragonLeft->setVisible(false);

	imgLoginDragonRight = env->addImage(irr::core::recti(0, 0, 320, 320), wLogin);
	imgLoginDragonRight->setUseAlphaChannel(true);
	imgLoginDragonRight->setScaleImage(true);
	imgLoginDragonRight->setVisible(false);

	wLoginCard = env->addStaticText(L"", irr::core::recti(0, 0, 380, 340), false, false, wLogin, -1, true);
	wLoginCard->setBackgroundColor(irr::video::SColor(232, 9, 15, 32));
	stLoginTitle = env->addStaticText(L"INICIAR SESI\u00D3N", irr::core::recti(0, 0, 340, 34), false, false, wLoginCard);
	stLoginTitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stLoginTitle->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
	if(loginTitleFont) stLoginTitle->setOverrideFont(loginTitleFont);
	stLoginUserLbl = env->addStaticText(L"Usuario o Correo", irr::core::recti(0, 0, 340, 22), false, false, wLoginCard);
	stLoginUserLbl->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stLoginUserLbl->setOverrideFont(loginCardDescFont);
	else if(loginUiFont) stLoginUserLbl->setOverrideFont(loginUiFont);
	ebLoginUser = env->addEditBox(L"", irr::core::recti(0, 0, 340, 38), true, wLoginCard, EDIT_LOGIN_USER);
	if(loginCardDescFont) ebLoginUser->setOverrideFont(loginCardDescFont);
	else if(loginUiFont) ebLoginUser->setOverrideFont(loginUiFont);
	stLoginPassLbl = env->addStaticText(L"Contrase\u00F1a", irr::core::recti(0, 0, 340, 22), false, false, wLoginCard);
	stLoginPassLbl->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stLoginPassLbl->setOverrideFont(loginCardDescFont);
	else if(loginUiFont) stLoginPassLbl->setOverrideFont(loginUiFont);
	ebLoginPass = env->addEditBox(L"", irr::core::recti(0, 0, 340, 38), true, wLoginCard, EDIT_LOGIN_PASS);
	ebLoginPass->setPasswordBox(true, L'*');
	if(loginCardDescFont) ebLoginPass->setOverrideFont(loginCardDescFont);
	else if(loginUiFont) ebLoginPass->setOverrideFont(loginUiFont);
	stLoginStatus = env->addStaticText(L"\u25CF SERVIDOR EN L\u00CDNEA \u2022 anidimension.online", irr::core::recti(0, 0, 340, 22), false, true, wLoginCard);
	stLoginStatus->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stLoginStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardDescFont) stLoginStatus->setOverrideFont(loginCardDescFont);
	btnLoginSubmit = env->addButton(irr::core::recti(0, 0, 190, 40), wLoginCard, BUTTON_LOGIN_SUBMIT, L"INGRESAR");
	btnLoginSubmit->setDrawBorder(false);
	btnLoginSubmit->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardDescFont) btnLoginSubmit->setOverrideFont(loginCardDescFont);
	else if(loginUiFont) btnLoginSubmit->setOverrideFont(loginUiFont);
	btnLoginExit = env->addButton(irr::core::recti(0, 0, 130, 40), wLoginCard, BUTTON_LOGIN_EXIT, L"SALIR");
	btnLoginExit->setDrawBorder(false);
	btnLoginExit->setOverrideColor(irr::video::SColor(255, 248, 113, 113));
	if(loginCardDescFont) btnLoginExit->setOverrideFont(loginCardDescFont);
	else if(loginUiFont) btnLoginExit->setOverrideFont(loginUiFont);
	//lan mode
	wLanWindow = env->addWindow(Scale(220, 100, 800, 520), false, gDataManager->GetSysString(1200).data());
	defaultStrings.emplace_back(wLanWindow, 1200);
	wLanWindow->getCloseButton()->setVisible(false);
	wLanWindow->setVisible(false);
	irr::gui::IGUIElement* tmpptr = env->addStaticText(gDataManager->GetSysString(1220).data(), Scale(10, 30, 220, 50), false, false, wLanWindow);
	defaultStrings.emplace_back(tmpptr, 1220);
	ebNickName = env->addEditBox(gGameConfig->nickname.data(), Scale(110, 25, 450, 50), true, wLanWindow, EDITBOX_NICKNAME);
	ebNickName->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	lstHostList = env->addListBox(Scale(10, 60, 570, 320), wLanWindow, LISTBOX_LAN_HOST, true);
	lstHostList->setItemHeight(Scale(18));
	btnLanRefresh = env->addButton(Scale(240, 325, 340, 350), wLanWindow, BUTTON_LAN_REFRESH, gDataManager->GetSysString(1217).data());
	defaultStrings.emplace_back(btnLanRefresh, 1217);
	tmpptr = env->addStaticText(gDataManager->GetSysString(1221).data(), Scale(10, 360, 220, 380), false, false, wLanWindow);
	defaultStrings.emplace_back(tmpptr, 1221);
	ebJoinHost = env->addEditBox(gGameConfig->lasthost.data(), Scale(110, 355, 350, 380), true, wLanWindow);
	ebJoinHost->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	ebJoinPort = env->addEditBox(gGameConfig->lastport.data(), Scale(360, 355, 420, 380), true, wLanWindow, EDITBOX_PORT_BOX);
	ebJoinPort->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	tmpptr = env->addStaticText(gDataManager->GetSysString(1222).data(), Scale(10, 390, 220, 410), false, false, wLanWindow);
	defaultStrings.emplace_back(tmpptr, 1222);
	ebJoinPass = env->addEditBox(gGameConfig->roompass.data(), Scale(110, 385, 420, 410), true, wLanWindow);
	ebJoinPass->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnJoinHost = env->addButton(Scale(460, 355, 570, 380), wLanWindow, BUTTON_JOIN_HOST, gDataManager->GetSysString(1223).data());
	defaultStrings.emplace_back(btnJoinHost, 1223);
	btnJoinCancel = env->addButton(Scale(460, 385, 570, 410), wLanWindow, BUTTON_JOIN_CANCEL, gDataManager->GetSysString(1212).data());
	defaultStrings.emplace_back(btnJoinCancel, 1212);
	btnCreateHost = env->addButton(Scale(460, 25, 570, 50), wLanWindow, BUTTON_CREATE_HOST, gDataManager->GetSysString(1224).data());
	defaultStrings.emplace_back(btnCreateHost, 1224);

	PopulateGameHostWindows();
	PopulateAIBotWindow();
	PopulateAdventureModeWindow();

	//img
	wCardImg = env->addStaticText(L"", Scale(1, 1, 1 + CARD_IMG_WRAPPER_WIDTH, 1 + CARD_IMG_WRAPPER_HEIGHT), false, false, 0, -1, false);
	wCardImg->setDrawBackground(false);
	wCardImg->setDrawBorder(false);
	wCardImg->setVisible(false);
	imgCard = AlignElementWithParent(env->addImage(Scale(10, 9, 10 + CARD_IMG_WIDTH, 9 + CARD_IMG_HEIGHT), wCardImg));
	imgCard->setImage(imageManager.tCover[0]);
	imgCard->setScaleImage(true);
	imgCard->setUseAlphaChannel(true);
	//phase
	wPhase = env->addStaticText(L"", Scale(480, 310, 855, 330));
	wPhase->setVisible(false);
	btnDP = AlignElementWithParent(env->addButton(Scale(0, 0, 50, 20), wPhase, -1, L"\xff24\xff30"));
	btnDP->setEnabled(false);
	btnDP->setPressed(true);
	btnDP->setVisible(false);
	btnSP = AlignElementWithParent(env->addButton(Scale(0, 0, 50, 20), wPhase, -1, L"\xff33\xff30"));
	btnSP->setEnabled(false);
	btnSP->setPressed(true);
	btnSP->setVisible(false);
	btnM1 = AlignElementWithParent(env->addButton(Scale(160, 0, 210, 20), wPhase, -1, L"\xff2d\xff11"));
	btnM1->setEnabled(false);
	btnM1->setPressed(true);
	btnM1->setVisible(false);
	btnBP = AlignElementWithParent(env->addButton(Scale(160, 0, 210, 20), wPhase, BUTTON_BP, L"\xff22\xff30"));
	btnBP->setVisible(false);
	btnM2 = AlignElementWithParent(env->addButton(Scale(160, 0, 210, 20), wPhase, BUTTON_M2, L"\xff2d\xff12"));
	btnM2->setVisible(false);
	btnEP = AlignElementWithParent(env->addButton(Scale(320, 0, 370, 20), wPhase, BUTTON_EP, L"\xff25\xff30"));
	btnEP->setVisible(false);

	ApplyDuelBtnStyle(btnDP);
	ApplyDuelBtnStyle(btnSP);
	ApplyDuelBtnStyle(btnM1);
	ApplyDuelBtnStyle(btnBP);
	ApplyDuelBtnStyle(btnM2);
	ApplyDuelBtnStyle(btnEP);

	PopulateTabSettingsWindow();
	PopulateSettingsWindow();

	wBtnSettings = env->addWindow(Scale(0, 610, 30, 640));
	wBtnSettings->getCloseButton()->setVisible(false);
	wBtnSettings->setDraggable(false);
	wBtnSettings->setDrawTitlebar(false);
	wBtnSettings->setDrawBackground(false);
	wBtnSettings->setVisible(false);
	auto dimBtnSettings = Scale(0, 0, 30, 30);
	btnSettings = irr::gui::CGUIImageButton::addImageButton(env, dimBtnSettings, wBtnSettings, BUTTON_SHOW_SETTINGS);
	btnSettings->setDrawBorder(false);
	btnSettings->setImageSize(dimBtnSettings.getSize());
	btnSettings->setImage(imageManager.tSettings);
	//
	wHand = env->addWindow(Scale(500, 450, 825, 605), false, L"");
	wHand->getCloseButton()->setVisible(false);
	wHand->setDraggable(false);
	wHand->setDrawTitlebar(false);
	wHand->setDrawBackground(false);
	wHand->setVisible(false);
	for(int i = 0; i < 3; ++i) {
		auto dim = Scale(10 + 105 * i, 10, 105 + 105 * i, 144);
		btnHand[i] = irr::gui::CGUIImageButton::addImageButton(env, dim, wHand, BUTTON_HAND1 + i);
		btnHand[i]->setDrawBorder(false);
		btnHand[i]->setUseAlphaChannel(true);
		btnHand[i]->setImageSize(dim.getSize());
		btnHand[i]->setImage(imageManager.tHand[i]);
	}
	//
	wFTSelect = env->addWindow(Scale(550, 240, 780, 350), false, L"");
	wFTSelect->getCloseButton()->setVisible(false);
	wFTSelect->setDraggable(false);
	wFTSelect->setDrawTitlebar(false);
	wFTSelect->setDrawBackground(false);
	wFTSelect->setVisible(false);
	btnFirst = env->addButton(Scale(12, 8, 218, 46), wFTSelect, BUTTON_FIRST, L"Ir primero");
	defaultStrings.emplace_back(btnFirst, 100);
	ApplyDuelBtnStyle(btnFirst);
	btnFirst->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(adventureSelectFont) btnFirst->setOverrideFont(adventureSelectFont);
	btnSecond = env->addButton(Scale(12, 60, 218, 98), wFTSelect, BUTTON_SECOND, L"Ir segundo");
	defaultStrings.emplace_back(btnSecond, 101);
	ApplyDuelBtnStyle(btnSecond);
	btnSecond->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(adventureSelectFont) btnSecond->setOverrideFont(adventureSelectFont);
	//message (310)
	wMessage = env->addWindow(Scale(400, 185, 880, 385), false, gDataManager->GetSysString(1216).data());
	defaultStrings.emplace_back(wMessage, 1216);
	wMessage->getCloseButton()->setVisible(false);
	wMessage->setVisible(false);
	stMessage = irr::gui::CGUICustomText::addCustomText(L"", true, env, wMessage, -1, Scale(14, 28, 466, 138), true);
	stMessage->setBackgroundColor(irr::video::SColor(245, 12, 18, 32));
	stMessage->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	stMessage->setWordWrap(true);
	stMessage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnMsgOK = env->addButton(Scale(180, 148, 300, 184), wMessage, BUTTON_MSG_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnMsgOK, 1211);
	//auto fade message (310)
	wACMessage = env->addWindow(Scale(490, 240, 840, 300), false, L"");
	wACMessage->getCloseButton()->setVisible(false);
	wACMessage->setVisible(false);
	wACMessage->setDrawBackground(false);
	wACMessage->setDraggable(false);
	stACMessage = irr::gui::CGUICustomText::addCustomText(L"", true, env, wACMessage, -1, Scale(0, 0, 350, 60), true);
	stACMessage->setWordWrap(true);
	stACMessage->setBackgroundColor(skin::DUELFIELD_ANNOUNCE_TEXT_BACKGROUND_COLOR_VAL);
	auto tmp_color = skin::DUELFIELD_ANNOUNCE_TEXT_COLOR_VAL;
	if(tmp_color != 0)
		stACMessage->setOverrideColor(tmp_color);
	stACMessage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	//yes/no (310)
	wQuery = env->addWindow(Scale(490, 200, 840, 340), false, gDataManager->GetSysString(560).data());
	defaultStrings.emplace_back(wQuery, 560);
	wQuery->getCloseButton()->setVisible(false);
	wQuery->setVisible(false);
	stQMessage = irr::gui::CGUICustomText::addCustomText(L"", false, env, wQuery, -1, Scale(10, 20, 350, 100));
	stQMessage->setWordWrap(true);
	stQMessage->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	btnYes = env->addButton(Scale(100, 105, 150, 130), wQuery, BUTTON_YES, gDataManager->GetSysString(1213).data());
	defaultStrings.emplace_back(btnYes, 1213);
	btnNo = env->addButton(Scale(200, 105, 250, 130), wQuery, BUTTON_NO, gDataManager->GetSysString(1214).data());
	defaultStrings.emplace_back(btnNo, 1214);
	//options (310)
	wOptions = env->addWindow(Scale(490, 200, 840, 340), false, L"");
	wOptions->getCloseButton()->setVisible(false);
	wOptions->setVisible(false);
	stOptions = irr::gui::CGUICustomText::addCustomText(L"", false, env, wOptions, -1, Scale(20, 20, 350, 100));
	stOptions->setWordWrap(true);
	stOptions->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	btnOptionOK = env->addButton(Scale(130, 105, 220, 130), wOptions, BUTTON_OPTION_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnOptionOK, 1211);
	btnOptionp = env->addButton(Scale(20, 105, 60, 130), wOptions, BUTTON_OPTION_PREV, gDataManager->GetSysString(1432).data());
	defaultStrings.emplace_back(btnOptionp, 1432);
	btnOptionn = env->addButton(Scale(290, 105, 330, 130), wOptions, BUTTON_OPTION_NEXT, gDataManager->GetSysString(1433).data());
	defaultStrings.emplace_back(btnOptionn, 1433);
	for(int i = 0; i < 5; ++i) {
		btnOption[i] = env->addButton(Scale(10, 30 + 40 * i, 340, 60 + 40 * i), wOptions, BUTTON_OPTION_0 + i, L"");
	}
	scrOption = env->addScrollBar(false, Scale(350, 30, 365, 220), wOptions, SCROLL_OPTION_SELECT);
	scrOption->setLargeStep(1);
	scrOption->setSmallStep(1);
	scrOption->setMin(0);
	//pos select
	wPosSelect = env->addWindow(Scale(310, 180, 970, 440), false, gDataManager->GetSysString(561).data());
	defaultStrings.emplace_back(wPosSelect, 561);
	wPosSelect->getCloseButton()->setVisible(false);
	wPosSelect->setVisible(false);
	irr::core::dimension2di imgsize = { Scale<irr::s32>(CARD_IMG_WIDTH * 0.72f), Scale<irr::s32>(CARD_IMG_HEIGHT * 0.72f) };
	btnPSAU = irr::gui::CGUIImageButton::addImageButton(env, Scale(10, 45, 150, 220), wPosSelect, BUTTON_POS_AU);
	btnPSAU->setImageSize(imgsize);
	btnPSAD = irr::gui::CGUIImageButton::addImageButton(env, Scale(155, 45, 295, 220), wPosSelect, BUTTON_POS_AD);
	btnPSAD->setImageSize(imgsize);
	btnPSAD->setImage(imageManager.tCover[0]);
	btnPSDU = irr::gui::CGUIImageButton::addImageButton(env, Scale(300, 45, 440, 220), wPosSelect, BUTTON_POS_DU);
	btnPSDU->setImageSize(imgsize);
	btnPSDU->setImageRotation(270);
	btnPSDD = irr::gui::CGUIImageButton::addImageButton(env, Scale(445, 45, 585, 220), wPosSelect, BUTTON_POS_DD);
	btnPSDD->setImageSize(imgsize);
	btnPSDD->setImageRotation(270);
	btnPSDD->setImage(imageManager.tCover[0]);
	//card select
	imgsize = { Scale<irr::s32>(CARD_IMG_WIDTH * 0.68f), Scale<irr::s32>(CARD_IMG_HEIGHT * 0.68f) };
	wCardSelect = env->addWindow(Scale(300, 65, 1020, 455), false, L"");
	wCardSelect->getCloseButton()->setVisible(false);
	wCardSelect->setVisible(false);
	for(int i = 0; i < 5; ++i) {
		stCardPos[i] = env->addStaticText(L"", Scale(25 + 135 * i, 35, 150 + 135 * i, 58), true, false, wCardSelect, -1, true);
		stCardPos[i]->setBackgroundColor(0xff0f172a);
		stCardPos[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		btnCardSelect[i] = irr::gui::CGUIImageButton::addImageButton(env, Scale(25 + 135 * i, 62, 150 + 135 * i, 262), wCardSelect, BUTTON_CARD_0 + i);
		btnCardSelect[i]->setImageSize(imgsize);
		btnCardSelect[i]->setDrawBorder(false);
	}
	scrCardList = env->addScrollBar(true, Scale(25, 275, 695, 298), wCardSelect, SCROLL_CARD_SELECT);
	scrCardList->setLargeStep(scrCardList->getMax());
	btnSelectOK = env->addButton(Scale(300, 312, 420, 348), wCardSelect, BUTTON_CARD_SEL_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnSelectOK, 1211);
	//card display
	wCardDisplay = env->addWindow(Scale(300, 65, 1020, 455), false, L"");
	wCardDisplay->getCloseButton()->setVisible(false);
	wCardDisplay->setVisible(false);
	for(int i = 0; i < 5; ++i) {
		stDisplayPos[i] = env->addStaticText(L"", Scale(25 + 135 * i, 35, 150 + 135 * i, 58), true, false, wCardDisplay, -1, true);
		stDisplayPos[i]->setBackgroundColor(0xff0f172a);
		stDisplayPos[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		btnCardDisplay[i] = irr::gui::CGUIImageButton::addImageButton(env, Scale(25 + 135 * i, 62, 150 + 135 * i, 262), wCardDisplay, BUTTON_DISPLAY_0 + i);
		btnCardDisplay[i]->setImageSize(imgsize);
		btnCardDisplay[i]->setDrawBorder(false);
	}
	scrDisplayList = env->addScrollBar(true, Scale(25, 275, 695, 298), wCardDisplay, SCROLL_CARD_DISPLAY);
	btnDisplayOK = env->addButton(Scale(300, 312, 420, 348), wCardDisplay, BUTTON_CARD_DISP_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnDisplayOK, 1211);
	//announce number
	wANNumber = env->addWindow(Scale(550, 200, 780, 295), false, L"");
	wANNumber->getCloseButton()->setVisible(false);
	wANNumber->setVisible(false);
	cbANNumber =  AddComboBox(env, Scale(40, 30, 190, 50), wANNumber, -1);
	cbANNumber->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnANNumberOK = env->addButton(Scale(80, 60, 150, 85), wANNumber, BUTTON_ANNUMBER_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnANNumberOK, 1211);
	//announce card
	wANCard = env->addWindow(Scale(430, 170, 840, 370), false, L"");
	wANCard->getCloseButton()->setVisible(false);
	wANCard->setVisible(false);
	ebANCard = env->addEditBox(L"", Scale(20, 25, 390, 45), true, wANCard, EDITBOX_ANCARD);
	ebANCard->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	lstANCard = env->addListBox(Scale(20, 50, 390, 160), wANCard, LISTBOX_ANCARD, true);
	btnANCardOK = env->addButton(Scale(60, 165, 350, 190), wANCard, BUTTON_ANCARD_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnANCardOK, 1211);
	//announce attribute
	wANAttribute = env->addWindow(Scale(500, 200, 830, 285), false, gDataManager->GetSysString(562).data());
	defaultStrings.emplace_back(wANAttribute, 562);
	wANAttribute->getCloseButton()->setVisible(false);
	wANAttribute->setVisible(false);
	for(int i = 0; i < 7; ++i) {
		chkAttribute[i] = env->addCheckBox(false, Scale(10 + (i % 4) * 80, 25 + (i / 4) * 25, 90 + (i % 4) * 80, 50 + (i / 4) * 25),
										   wANAttribute, CHECK_ATTRIBUTE, gDataManager->GetSysString(1010 + i).data());
		defaultStrings.emplace_back(chkAttribute[i], 1010 + i);
	}
	//announce race
	wANRace = env->addWindow(Scale(480, 200, 850, 410), false, gDataManager->GetSysString(563).data());
	defaultStrings.emplace_back(wANRace, 563);
	wANRace->getCloseButton()->setVisible(false);
	wANRace->setVisible(false);
	{
		auto tmpPanel = irr::gui::Panel::addPanel(env, wANRace, -1, wANRace->getClientRect(), true, false);
		auto crPanel = tmpPanel->getSubpanel();
		for(int i = 0; i < static_cast<int>(sizeofarr(chkRace)); ++i) {
			auto string = gDataManager->GetRaceStringIndex(i);
			chkRace[i] = env->addCheckBox(false, Scale(10 + (i % 3) * 120, (i / 3) * 25, 150 + (i % 3) * 120, 25 + (i / 3) * 25),
										  crPanel, CHECK_RACE, gDataManager->GetSysString(string).data());
			defaultStrings.emplace_back(chkRace[i], string);
		}
	}
	//selection hint
	stHintMsg = env->addStaticText(L"", Scale(500, 60, 820, 90), true, false, 0, -1, false);
	stHintMsg->setBackgroundColor(skin::DUELFIELD_TOOLTIP_TEXT_BACKGROUND_COLOR_VAL);
	tmp_color = skin::DUELFIELD_TOOLTIP_TEXT_COLOR_VAL;
	if(tmp_color != 0)
		stHintMsg->setOverrideColor(tmp_color);
	stHintMsg->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stHintMsg->setVisible(false);
	//cmd menu
	wCmdMenu = env->addWindow(Scale(10, 10, 110, 179), false, L"");
	wCmdMenu->setDrawTitlebar(false);
	wCmdMenu->setDrawBackground(false);
	wCmdMenu->setVisible(false);
	wCmdMenu->getCloseButton()->setVisible(false);
	btnActivate = env->addButton(Scale(1, 1, 99, 21), wCmdMenu, BUTTON_CMD_ACTIVATE, gDataManager->GetSysString(1150).data());
	defaultStrings.emplace_back(btnActivate, 1150);
	btnSummon = env->addButton(Scale(1, 22, 99, 42), wCmdMenu, BUTTON_CMD_SUMMON, gDataManager->GetSysString(1151).data());
	defaultStrings.emplace_back(btnSummon, 1151);
	btnSPSummon = env->addButton(Scale(1, 43, 99, 63), wCmdMenu, BUTTON_CMD_SPSUMMON, gDataManager->GetSysString(1152).data());
	defaultStrings.emplace_back(btnSPSummon, 1152);
	btnMSet = env->addButton(Scale(1, 64, 99, 84), wCmdMenu, BUTTON_CMD_MSET, gDataManager->GetSysString(1153).data());
	defaultStrings.emplace_back(btnMSet, 1153);
	btnSSet = env->addButton(Scale(1, 85, 99, 105), wCmdMenu, BUTTON_CMD_SSET, gDataManager->GetSysString(1153).data());
	defaultStrings.emplace_back(btnSSet, 1153);
	btnRepos = env->addButton(Scale(1, 106, 99, 126), wCmdMenu, BUTTON_CMD_REPOS, gDataManager->GetSysString(1154).data());
	defaultStrings.emplace_back(btnRepos, 1154);
	btnAttack = env->addButton(Scale(1, 127, 99, 147), wCmdMenu, BUTTON_CMD_ATTACK, gDataManager->GetSysString(1157).data());
	defaultStrings.emplace_back(btnAttack, 1157);
	btnShowList = env->addButton(Scale(1, 148, 99, 168), wCmdMenu, BUTTON_CMD_SHOWLIST, gDataManager->GetSysString(1158).data());
	defaultStrings.emplace_back(btnShowList, 1158);
	btnOperation = env->addButton(Scale(1, 169, 99, 189), wCmdMenu, BUTTON_CMD_ACTIVATE, gDataManager->GetSysString(1161).data());
	defaultStrings.emplace_back(btnOperation, 1161);
	btnReset = env->addButton(Scale(1, 190, 99, 210), wCmdMenu, BUTTON_CMD_RESET, gDataManager->GetSysString(1162).data());
	defaultStrings.emplace_back(btnReset, 1162);

	auto applyCmdBtnStyle = [&](irr::gui::IGUIButton* b) {
		if(!b) return;
		if(tFlatBtnBlue) {
			b->setImage(tFlatBtnBlue);
			b->setPressedImage(tFlatBtnBlue);
			b->setScaleImage(true);
			b->setUseAlphaChannel(true);
		} else if(tFlatBtnDark) {
			b->setImage(tFlatBtnDark);
			b->setPressedImage(tFlatBtnDark);
			b->setScaleImage(true);
			b->setUseAlphaChannel(true);
		}
		b->setDrawBorder(false);
	};
	applyCmdBtnStyle(btnActivate);
	applyCmdBtnStyle(btnSummon);
	applyCmdBtnStyle(btnSPSummon);
	applyCmdBtnStyle(btnMSet);
	applyCmdBtnStyle(btnSSet);
	applyCmdBtnStyle(btnRepos);
	applyCmdBtnStyle(btnAttack);
	applyCmdBtnStyle(btnShowList);
	applyCmdBtnStyle(btnOperation);
	applyCmdBtnStyle(btnReset);
	//deck edit
	wDeckEdit = AlignElementWithParent(env->addStaticText(L"", Scale(309, 8, 605, 130), true, false, 0, -1, true));
	wDeckEdit->setVisible(false);
	stBanlist = env->addStaticText(gDataManager->GetSysString(1300).data(), Scale(10, 9, 100, 29), false, false, wDeckEdit);
	defaultStrings.emplace_back(stBanlist, 1300);
	cbDBLFList = AlignElementWithParent(AddComboBox(env, Scale(80, 5, 220, 30), wDeckEdit, COMBOBOX_DBLFLIST));
	cbDBLFList->setMaxSelectionRows(10);
	btnSetActiveDeck = AlignElementWithParent(env->addButton(Scale(225, 5, 290, 30), wDeckEdit, BUTTON_SET_ACTIVE_DECK, L"Activo"));
	stDeck = env->addStaticText(gDataManager->GetSysString(1301).data(), Scale(10, 39, 100, 59), false, false, wDeckEdit);
	defaultStrings.emplace_back(stDeck, 1301);
	cbDBDecks = AlignElementWithParent(AddComboBox(env, Scale(80, 35, 220, 60), wDeckEdit, COMBOBOX_DBDECKS));
	cbDBDecks->setMaxSelectionRows(15);

	btnSaveDeck = AlignElementWithParent(env->addButton(Scale(225, 35, 290, 60), wDeckEdit, BUTTON_SAVE_DECK, gDataManager->GetSysString(1302).data()));
	defaultStrings.emplace_back(btnSaveDeck, 1302);
	btnRenameDeck = AlignElementWithParent(env->addButton(Scale(5, 65, 75, 90), wDeckEdit, BUTTON_RENAME_DECK, gDataManager->GetSysString(1362).data()));
	defaultStrings.emplace_back(btnRenameDeck, 1362);
	ebDeckname = AlignElementWithParent(env->addEditBox(L"", Scale(80, 65, 220, 90), true, wDeckEdit, EDITBOX_DECK_NAME));
	ebDeckname->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnSaveDeckAs = AlignElementWithParent(env->addButton(Scale(225, 65, 290, 90), wDeckEdit, BUTTON_SAVE_DECK_AS, gDataManager->GetSysString(1303).data()));
	defaultStrings.emplace_back(btnSaveDeckAs, 1303);
	btnShuffleDeck = AlignElementWithParent(env->addButton(Scale(5, 95, 75, 120), wDeckEdit, BUTTON_SHUFFLE_DECK, gDataManager->GetSysString(1307).data()));
	defaultStrings.emplace_back(btnShuffleDeck, 1307);
	btnSortDeck = AlignElementWithParent(env->addButton(Scale(80, 95, 145, 120), wDeckEdit, BUTTON_SORT_DECK, gDataManager->GetSysString(1305).data()));
	defaultStrings.emplace_back(btnSortDeck, 1305);
	btnClearDeck = AlignElementWithParent(env->addButton(Scale(155, 95, 220, 120), wDeckEdit, BUTTON_CLEAR_DECK, gDataManager->GetSysString(1304).data()));
	defaultStrings.emplace_back(btnClearDeck, 1304);
	btnDeleteDeck = AlignElementWithParent(env->addButton(Scale(225, 95, 290, 120), wDeckEdit, BUTTON_DELETE_DECK, gDataManager->GetSysString(1308).data()));
	defaultStrings.emplace_back(btnDeleteDeck, 1308);
	btnSellCard = AlignElementWithParent(env->addButton(Scale(205, 140, 295, 180), nullptr, BUTTON_SELL_CARD, L"Vender"));
	btnSellCard->setVisible(false);
	btnSellCard->setEnabled(false);
	btnSideOK = AlignElementWithParent(env->addButton(Scale(510, 40, 820, 80), nullptr, BUTTON_SIDE_OK, gDataManager->GetSysString(1334).data()));
	defaultStrings.emplace_back(btnSideOK, 1334);
	btnSideOK->setVisible(false);
	btnSideShuffle = AlignElementWithParent(env->addButton(Scale(310, 100, 370, 130), nullptr, BUTTON_SHUFFLE_DECK, gDataManager->GetSysString(1307).data()));
	defaultStrings.emplace_back(btnSideShuffle, 1307);
	btnSideShuffle->setVisible(false);
	btnSideSort = AlignElementWithParent(env->addButton(Scale(375, 100, 435, 130), nullptr, BUTTON_SORT_DECK, gDataManager->GetSysString(1305).data()));
	defaultStrings.emplace_back(btnSideSort, 1305);
	btnSideSort->setVisible(false);
	btnSideReload = AlignElementWithParent(env->addButton(Scale(440, 100, 500, 130), nullptr, BUTTON_SIDE_RELOAD, gDataManager->GetSysString(1309).data()));
	defaultStrings.emplace_back(btnSideReload, 1309);
	btnSideReload->setVisible(false);
	btnHandTest = AlignElementWithParent(env->addButton(Scale(205, 90, 295, 130), nullptr, BUTTON_HAND_TEST, gDataManager->GetSysString(1297).data()));
	defaultStrings.emplace_back(btnHandTest, 1297);
	btnHandTest->setVisible(false);

	btnHandTestSettings = AlignElementWithParent(env->addButton(Scale(205, 140, 295, 180), 0, BUTTON_HAND_TEST_SETTINGS, L""));
	btnHandTestSettings->setVisible(false);

	stHandTestSettings = AlignElementWithParent(irr::gui::CGUICustomText::addCustomText(gDataManager->GetSysString(1375).data(), false, env, btnHandTestSettings, -1, Scale(0, 0, 90, 40)));
	stHandTestSettings->setWordWrap(true);
	stHandTestSettings->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	defaultStrings.emplace_back(stHandTestSettings, 1375);

	wHandTest = env->addWindow(Scale(mainMenuLeftX, 200, mainMenuRightX, 450), false, gDataManager->GetSysString(1297).data());
	wHandTest->getCloseButton()->setVisible(false);
	wHandTest->setVisible(false);
	defaultStrings.emplace_back(wHandTest, 1297);
	offset = 0;
	auto nextHandTestRow = [&offset,this](int leftRail, int rightRail, bool increment = true) {
		if(increment) offset += 35;
		return Scale(leftRail, offset, rightRail, offset + 25);
	};
	chkHandTestNoOpponent = env->addCheckBox(false, nextHandTestRow(10, mainMenuWidth - 10), wHandTest, -1, gDataManager->GetSysString(2081).data());
	defaultStrings.emplace_back(chkHandTestNoOpponent, 2081);
	chkHandTestNoShuffle = env->addCheckBox(false, nextHandTestRow(10, mainMenuWidth - 10), wHandTest, -1, gDataManager->GetSysString(1230).data());
	defaultStrings.emplace_back(chkHandTestNoShuffle, 1230);
	tmpptr = env->addStaticText(gDataManager->GetSysString(1232).data(), nextHandTestRow(10, 90), false, false, wHandTest);
	defaultStrings.emplace_back(tmpptr, 1232);
	ebHandTestStartHand = env->addEditBox(L"5", nextHandTestRow(95, 175, false), true, wHandTest, EDITBOX_NUMERIC);
	ebHandTestStartHand->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	tmpptr = env->addStaticText(gDataManager->GetSysString(1236).data(), nextHandTestRow(10, 90), false, false, wHandTest);
	defaultStrings.emplace_back(tmpptr, 1236);
	cbHandTestDuelRule = AddComboBox(env, nextHandTestRow(95, mainMenuWidth - 10, false), wHandTest);
	ReloadCBDuelRule(cbHandTestDuelRule);
	cbHandTestDuelRule->setSelected(4);
	chkHandTestSaveReplay = env->addCheckBox(gGameConfig->saveHandTest, nextHandTestRow(10, mainMenuWidth - 10), wHandTest, CHECKBOX_SAVE_HAND_TEST_REPLAY, gDataManager->GetSysString(2077).data());
	defaultStrings.emplace_back(chkHandTestSaveReplay, 2077);
	tmpptr = env->addButton(nextHandTestRow(10, mainMenuWidth / 2 - 5), wHandTest, BUTTON_HAND_TEST_CANCEL, gDataManager->GetSysString(1210).data()); // cancel
	defaultStrings.emplace_back(tmpptr, 1210);
	tmpptr = env->addButton(nextHandTestRow(mainMenuWidth / 2 + 5, mainMenuWidth - 10, false), wHandTest, BUTTON_HAND_TEST_START, gDataManager->GetSysString(1215).data()); // start
	defaultStrings.emplace_back(tmpptr, 1215);
	//

	btnYdkeManage = AlignElementWithParent(env->addButton(Scale(205, 190, 295, 230), 0, BUTTON_DECK_YDKE_MANAGE, gDataManager->GetSysString(2083).data()));
	defaultStrings.emplace_back(btnYdkeManage, 2083);
	btnYdkeManage->setVisible(false);
	btnYdkeManage->setEnabled(true);

	wYdkeManage = env->addWindow(Scale(mainMenuLeftX, 200, mainMenuRightX, 450), false, gDataManager->GetSysString(2084).data());
	defaultStrings.emplace_back(wYdkeManage, 2084);
	wYdkeManage->getCloseButton()->setVisible(false);
	wYdkeManage->setVisible(false);
	offset = 30;
	auto nextYdkeManageRow = [&offset, &mainMenuWidth, this](bool increment = true) {
		if(increment) offset += 55;
		return Scale(10, offset, mainMenuWidth - 10, offset + 40);
	};
	tmpptr = env->addButton(nextYdkeManageRow(false), wYdkeManage, BUTTON_IMPORT_YDKE, gDataManager->GetSysString(2085).data());
	defaultStrings.emplace_back(tmpptr, 2085);
	tmpptr = env->addButton(nextYdkeManageRow(), wYdkeManage, BUTTON_EXPORT_YDKE, gDataManager->GetSysString(2086).data());
	defaultStrings.emplace_back(tmpptr, 2086);
	tmpptr = env->addButton(nextYdkeManageRow(), wYdkeManage, BUTTON_EXPORT_DECK_PLAINTEXT, gDataManager->GetSysString(2087).data());
	defaultStrings.emplace_back(tmpptr, 2087);
	tmpptr = env->addButton(nextYdkeManageRow(), wYdkeManage, BUTTON_CLOSE_YDKE_WINDOW, gDataManager->GetSysString(1210).data());
	defaultStrings.emplace_back(tmpptr, 1210);
	//
	scrFilter = AlignElementWithParent(env->addScrollBar(false, Scale(999, 161, 1019, 629), 0, SCROLL_FILTER));
	scrFilter->setLargeStep(DECK_SEARCH_SCROLL_STEP);
	scrFilter->setSmallStep(DECK_SEARCH_SCROLL_STEP);
	scrFilter->setVisible(false);
	//sort type
	wSort = AlignElementWithParent(env->addStaticText(L"", Scale(930, 132, 1020, 156), true, false, 0, -1, true));
	cbSortType = AlignElementWithParent(AddComboBox(env, Scale(10, 2, 85, 22), wSort, COMBOBOX_SORTTYPE));
	cbSortType->setMaxSelectionRows(10);
	ReloadCBSortType();
	wSort->setVisible(false);
	//filters
	wFilter = AlignElementWithParent(env->addStaticText(L"", Scale(610, 8, 1020, 130), true, false, 0, -1, true));
	wFilter->setVisible(false);
	stCategory = env->addStaticText(gDataManager->GetSysString(1311).data(), Scale(10, 5, 70, 25), false, false, wFilter);
	defaultStrings.emplace_back(stCategory, 1311);
	cbCardType = AlignElementWithParent(AddComboBox(env, Scale(60, 3, 120, 23), wFilter, COMBOBOX_MAINTYPE));
	ReloadCBCardType();
	cbCardType2 = AlignElementWithParent(AddComboBox(env, Scale(130, 3, 190, 23), wFilter, COMBOBOX_SECONDTYPE));
	cbCardType2->setMaxSelectionRows(20);
	cbCardType2->addItem(gDataManager->GetSysString(1310).data(), 0);
	chkAnime = AlignElementWithParent(env->addCheckBox(gGameConfig->chkAnime, Scale(10, 96, 150, 118), wFilter, CHECKBOX_SHOW_ANIME, gDataManager->GetSysString(1999).data()));
	defaultStrings.emplace_back(chkAnime, 1999);
	stLimit = env->addStaticText(gDataManager->GetSysString(1315).data(), Scale(205, 5, 280, 25), false, false, wFilter);
	defaultStrings.emplace_back(stLimit, 1315);
	cbLimit = AlignElementWithParent(AddComboBox(env, Scale(260, 3, 390, 23), wFilter, COMBOBOX_OTHER_FILT));
	cbLimit->setMaxSelectionRows(10);
	ReloadCBLimit();
	stAttribute = env->addStaticText(gDataManager->GetSysString(1319).data(), Scale(10, 28, 70, 48), false, false, wFilter);
	defaultStrings.emplace_back(stAttribute, 1319);
	cbAttribute = AlignElementWithParent(AddComboBox(env, Scale(60, 26, 190, 46), wFilter, COMBOBOX_OTHER_FILT));
	cbAttribute->setMaxSelectionRows(10);
	ReloadCBAttribute();
	stRace = env->addStaticText(gDataManager->GetSysString(1321).data(), Scale(10, 51, 70, 71), false, false, wFilter);
	defaultStrings.emplace_back(stRace, 1321);
	cbRace = AlignElementWithParent(AddComboBox(env, Scale(60, 49, 190, 69), wFilter, COMBOBOX_OTHER_FILT));
	cbRace->setMaxSelectionRows(10);
	ReloadCBRace();
	stAttack = env->addStaticText(gDataManager->GetSysString(1322).data(), Scale(205, 28, 280, 48), false, false, wFilter);
	defaultStrings.emplace_back(stAttack, 1322);
	ebAttack = AlignElementWithParent(env->addEditBox(L"", Scale(260, 26, 340, 46), true, wFilter, EDITBOX_ATTACK));
	ebAttack->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stDefense = env->addStaticText(gDataManager->GetSysString(1323).data(), Scale(205, 51, 280, 71), false, false, wFilter);
	defaultStrings.emplace_back(stDefense, 1323);
	ebDefense = AlignElementWithParent(env->addEditBox(L"", Scale(260, 49, 340, 69), true, wFilter, EDITBOX_DEFENSE));
	ebDefense->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stStar = env->addStaticText(gDataManager->GetSysString(1324).data(), Scale(10, 74, 80, 94), false, false, wFilter);
	defaultStrings.emplace_back(stStar, 1324);
	ebStar = AlignElementWithParent(env->addEditBox(L"", Scale(60, 72, 100, 92), true, wFilter, EDITBOX_STAR));
	ebStar->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stScale = env->addStaticText(gDataManager->GetSysString(1336).data(), Scale(110, 74, 150, 94), false, false, wFilter);
	defaultStrings.emplace_back(stScale, 1336);
	ebScale = AlignElementWithParent(env->addEditBox(L"", Scale(150, 72, 190, 92), true, wFilter, EDITBOX_SCALE));
	ebScale->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stSearch = env->addStaticText(gDataManager->GetSysString(1325).data(), Scale(205, 74, 280, 94), false, false, wFilter);
	defaultStrings.emplace_back(stSearch, 1325);
	ebCardName = AlignElementWithParent(env->addEditBox(L"", Scale(260, 72, 390, 92), true, wFilter, EDITBOX_KEYWORD));
	ebCardName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnEffectFilter = AlignElementWithParent(env->addButton(Scale(345, 28, 390, 69), wFilter, BUTTON_EFFECT_FILTER, gDataManager->GetSysString(1326).data()));
	defaultStrings.emplace_back(btnEffectFilter, 1326);
	btnStartFilter = AlignElementWithParent(env->addButton(Scale(327, 96, 390, 118), wFilter, BUTTON_START_FILTER, gDataManager->GetSysString(1327).data()));
	defaultStrings.emplace_back(btnStartFilter, 1327);
	btnClearFilter = AlignElementWithParent(env->addButton(Scale(260, 96, 322, 118), wFilter, BUTTON_CLEAR_FILTER, gDataManager->GetSysString(1304).data()));
	defaultStrings.emplace_back(btnClearFilter, 1304);
	wCategories = env->addWindow(Scale(450, 60, 1000, 270), false, L"");
	wCategories->getCloseButton()->setVisible(false);
	wCategories->setDrawTitlebar(false);
	wCategories->setDraggable(false);
	wCategories->setVisible(false);
	btnCategoryOK = env->addButton(Scale(200, 175, 300, 200), wCategories, BUTTON_CATEGORY_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnCategoryOK, 1211);
	for(int i = 0; i < 32; ++i) {
		chkCategory[i] = env->addCheckBox(false, Scale(10 + (i % 4) * 130, 10 + (i / 4) * 20, 140 + (i % 4) * 130, 30 + (i / 4) * 20), wCategories, -1, gDataManager->GetSysString(1100 + i).data());
		defaultStrings.emplace_back(chkCategory[i], 1100 + i);
	}
	btnMarksFilter = AlignElementWithParent(env->addButton(Scale(155, 96, 240, 118), wFilter, BUTTON_MARKS_FILTER, gDataManager->GetSysString(1374).data()));
	defaultStrings.emplace_back(btnMarksFilter, 1374);
	wLinkMarks = env->addWindow(Scale(700, 30, 820, 150), false, L"");
	wLinkMarks->getCloseButton()->setVisible(false);
	wLinkMarks->setDrawTitlebar(false);
	wLinkMarks->setDraggable(false);
	wLinkMarks->setVisible(false);
	btnMarksOK = env->addButton(Scale(45, 45, 75, 75), wLinkMarks, BUTTON_MARKERS_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnMarksOK, 1211);
	btnMark[0] = env->addButton(Scale(10, 10, 40, 40), wLinkMarks, -1, L"\u2196");
	btnMark[1] = env->addButton(Scale(45, 10, 75, 40), wLinkMarks, -1, L"\u2191");
	btnMark[2] = env->addButton(Scale(80, 10, 110, 40), wLinkMarks, -1, L"\u2197");
	btnMark[3] = env->addButton(Scale(10, 45, 40, 75), wLinkMarks, -1, L"\u2190");
	btnMark[4] = env->addButton(Scale(80, 45, 110, 75), wLinkMarks, -1, L"\u2192");
	btnMark[5] = env->addButton(Scale(10, 80, 40, 110), wLinkMarks, -1, L"\u2199");
	btnMark[6] = env->addButton(Scale(45, 80, 75, 110), wLinkMarks, -1, L"\u2193");
	btnMark[7] = env->addButton(Scale(80, 80, 110, 110), wLinkMarks, -1, L"\u2198");
	for(int i=0;i<8;i++)
		btnMark[i]->setIsPushButton(true);
	//replay window
	wReplay = env->addWindow(Scale(220, 100, 800, 520), false, gDataManager->GetSysString(1202).data());
	defaultStrings.emplace_back(wReplay, 1202);
	wReplay->getCloseButton()->setVisible(false);
	wReplay->setDrawTitlebar(false);
	wReplay->setDrawBackground(false);
	wReplay->setDraggable(false);
	wReplay->setVisible(false);
	lstReplayList = irr::gui::CGUIFileSelectListBox::addFileSelectListBox(env, wReplay, LISTBOX_REPLAY_LIST, Scale(10, 30, 350, 400), true, true, false);
	lstReplayList->setWorkingPath(L"./replay", true);
	lstReplayList->addFilteredExtensions({L"yrp", L"yrpx"});
	lstReplayList->setItemHeight(Scale(22));
	lstReplayList->setVisible(false);
	btnLoadReplay = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_LOAD_REPLAY, gDataManager->GetSysString(1348).data());
	defaultStrings.emplace_back(btnLoadReplay, 1348);
	btnLoadReplay->setEnabled(false);
	btnDeleteReplay = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_DELETE_REPLAY, gDataManager->GetSysString(1361).data());
	defaultStrings.emplace_back(btnDeleteReplay, 1361);
	btnDeleteReplay->setEnabled(false);
	btnRenameReplay = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_RENAME_REPLAY, gDataManager->GetSysString(1362).data());
	defaultStrings.emplace_back(btnRenameReplay, 1362);
	btnRenameReplay->setEnabled(false);
	btnReplayCancel = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_CANCEL_REPLAY, L"Volver al Lobby");
	btnReplayCancel->setEnabled(true);
	stReplayInfoTitle = env->addStaticText(L"DETALLES DEL DUELO", irr::core::recti(0, 0, 10, 10), false, false, wReplay);
	stReplayInfo = irr::gui::CGUICustomText::addCustomText(L"", false, env, wReplay, -1, irr::core::recti(0, 0, 10, 10));
	stReplayInfo->setWordWrap(true);
	stReplayInfo->setVisible(false);
	btnExportDeck = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_EXPORT_DECK, gDataManager->GetSysString(1358).data());
	defaultStrings.emplace_back(btnExportDeck, 1358);
	btnExportDeck->setEnabled(false);
	btnExportDeck->setVisible(false);
	btnShareReplay = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_SHARE_REPLAY, gDataManager->GetSysString(1378).data());
	defaultStrings.emplace_back(btnShareReplay, 1378);
	btnShareReplay->setEnabled(false);
	btnShareReplay->setVisible(false);
	chkYrp = env->addCheckBox(false, irr::core::recti(0, 0, 10, 10), wReplay, -1, gDataManager->GetSysString(1356).data());
	defaultStrings.emplace_back(chkYrp, 1356);
	chkYrp->setVisible(false);
	stReplayStartTurnLbl = env->addStaticText(gDataManager->GetSysString(1353).data(), irr::core::recti(0, 0, 10, 10), false, true, wReplay);
	defaultStrings.emplace_back(stReplayStartTurnLbl, 1353);
	stReplayStartTurnLbl->setVisible(false);
	ebRepStartTurn = env->addEditBox(L"", irr::core::recti(0, 0, 10, 10), true, wReplay, -1);
	ebRepStartTurn->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	ebRepStartTurn->setVisible(false);
	PopulateEconomyScreens();
	InstallCrashHandlers();
	UploadPendingCrashReport();
	//single play window
	wSinglePlay = env->addWindow(Scale(220, 100, 800, 520), false, gDataManager->GetSysString(1201).data());
	defaultStrings.emplace_back(wSinglePlay, 1201);
	wSinglePlay->getCloseButton()->setVisible(false);
	wSinglePlay->setVisible(false);
	lstSinglePlayList = irr::gui::CGUIFileSelectListBox::addFileSelectListBox(env, wSinglePlay, LISTBOX_SINGLEPLAY_LIST, Scale(10, 30, 350, 400), true, true, false);
	lstSinglePlayList->setItemHeight(Scale(18));
	lstSinglePlayList->setWorkingPath(L"./puzzles", true);
	lstSinglePlayList->addFilteredExtensions({L"lua"});
	btnLoadSinglePlay = env->addButton(Scale(470, 355, 570, 380), wSinglePlay, BUTTON_LOAD_SINGLEPLAY, gDataManager->GetSysString(1357).data());
	defaultStrings.emplace_back(btnLoadSinglePlay, 1357);
	btnLoadSinglePlay->setEnabled(false);
	btnOpenSinglePlay = env->addButton(Scale(470, 325, 570, 350), wSinglePlay, BUTTON_OPEN_SINGLEPLAY, gDataManager->GetSysString(1377).data());
	defaultStrings.emplace_back(btnOpenSinglePlay, 1377);
	btnOpenSinglePlay->setEnabled(false);
	btnShareSinglePlay = env->addButton(Scale(360, 325, 460, 350), wSinglePlay, BUTTON_SHARE_SINGLEPLAY, gDataManager->GetSysString(1378).data());
	defaultStrings.emplace_back(btnShareSinglePlay, 1378);
	btnShareSinglePlay->setEnabled(false);
#if !EDOPRO_ANDROID
	btnShareSinglePlay->setVisible(false);
#endif
	btnDeleteSinglePlay = env->addButton(Scale(360, 355, 460, 380), wSinglePlay, BUTTON_DELETE_SINGLEPLAY, gDataManager->GetSysString(1361).data());
	defaultStrings.emplace_back(btnDeleteSinglePlay, 1361);
	btnDeleteSinglePlay->setEnabled(false);
	btnRenameSinglePlay = env->addButton(Scale(360, 385, 460, 410), wSinglePlay, BUTTON_RENAME_SINGLEPLAY, gDataManager->GetSysString(1362).data());
	defaultStrings.emplace_back(btnRenameSinglePlay, 1362);
	btnRenameSinglePlay->setEnabled(false);
	btnSinglePlayCancel = env->addButton(Scale(470, 385, 570, 410), wSinglePlay, BUTTON_CANCEL_SINGLEPLAY, gDataManager->GetSysString(1210).data());
	defaultStrings.emplace_back(btnSinglePlayCancel, 1210);
 	tmpptr = env->addStaticText(gDataManager->GetSysString(1352).data(), Scale(360, 30, 570, 50), false, true, wSinglePlay);
	defaultStrings.emplace_back(tmpptr, 1352);
	stSinglePlayInfo = irr::gui::CGUICustomText::addCustomText(L"", false, env, wSinglePlay, -1, Scale(350, 60, 570, 320));
	((irr::gui::CGUICustomText*)stSinglePlayInfo)->enableScrollBar();
	stSinglePlayInfo->setWordWrap(true);
	//replay save
	wFileSave = env->addWindow(Scale(510, 200, 820, 320), false, gDataManager->GetSysString(1340).data());
	defaultStrings.emplace_back(wFileSave, 1340);
	wFileSave->getCloseButton()->setVisible(false);
	wFileSave->setVisible(false);
	stFileSaveHint = env->addStaticText(gDataManager->GetSysString(1342).data(), Scale(20, 25, 290, 45), false, false, wFileSave);
	ebFileSaveName =  env->addEditBox(L"", Scale(20, 50, 290, 70), true, wFileSave, EDITBOX_FILE_NAME);
	ebFileSaveName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnFileSaveYes = env->addButton(Scale(70, 80, 140, 105), wFileSave, BUTTON_FILE_SAVE, gDataManager->GetSysString(1341).data());
	defaultStrings.emplace_back(btnFileSaveYes, 1341);
	btnFileSaveNo = env->addButton(Scale(170, 80, 240, 105), wFileSave, BUTTON_FILE_CANCEL, gDataManager->GetSysString(1212).data());
	defaultStrings.emplace_back(btnFileSaveNo, 1212);
	//replay control
	wReplayControl = AlignElementWithParent(env->addStaticText(L"", Scale(205, 143, 295, 273), true, false, 0, -1, true));
	wReplayControl->setVisible(false);
	btnReplayStart = AlignElementWithParent(env->addButton(Scale(5, 5, 85, 25), wReplayControl, BUTTON_REPLAY_START, gDataManager->GetSysString(1343).data()));
	defaultStrings.emplace_back(btnReplayStart, 1343);
	btnReplayPause = AlignElementWithParent(env->addButton(Scale(5, 5, 85, 25), wReplayControl, BUTTON_REPLAY_PAUSE, gDataManager->GetSysString(1344).data()));
	defaultStrings.emplace_back(btnReplayPause, 1344);
	btnReplayStep = AlignElementWithParent(env->addButton(Scale(5, 55, 85, 75), wReplayControl, BUTTON_REPLAY_STEP, gDataManager->GetSysString(1345).data()));
	defaultStrings.emplace_back(btnReplayStep, 1345);
	btnReplayUndo = AlignElementWithParent(env->addButton(Scale(5, 80, 85, 100), wReplayControl, BUTTON_REPLAY_UNDO, gDataManager->GetSysString(1360).data()));
	defaultStrings.emplace_back(btnReplayUndo, 1360);
	btnReplaySwap = AlignElementWithParent(env->addButton(Scale(5, 30, 85, 50), wReplayControl, BUTTON_REPLAY_SWAP, gDataManager->GetSysString(1346).data()));
	defaultStrings.emplace_back(btnReplaySwap, 1346);
	btnReplayExit = AlignElementWithParent(env->addButton(Scale(5, 105, 85, 125), wReplayControl, BUTTON_REPLAY_EXIT, gDataManager->GetSysString(1347).data()));
	defaultStrings.emplace_back(btnReplayExit, 1347);
	//chat
	wChat = AlignElementWithParent(env->addWindow(Scale(305, 615, 1020, 640), false, L""));
	wChat->getCloseButton()->setVisible(false);
	wChat->setDraggable(false);
	wChat->setDrawTitlebar(false);
	wChat->setVisible(false);
	ebChatInput = env->addEditBox(L"", Scale(3, 2, 710, 22), true, wChat, EDITBOX_CHAT);
	ebChatInput->setAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT);
	//swap
	btnSpectatorSwap = AlignElementWithParent(env->addButton(Scale(205, 100, 295, 135), 0, BUTTON_REPLAY_SWAP, gDataManager->GetSysString(1346).data()));
	defaultStrings.emplace_back(btnSpectatorSwap, 1346);
	btnSpectatorSwap->setVisible(false);
	//chain buttons
	btnChainIgnore = AlignElementWithParent(env->addButton(Scale(205, 50, 295, 82), 0, BUTTON_CHAIN_IGNORE, gDataManager->GetSysString(1292).data()));
	defaultStrings.emplace_back(btnChainIgnore, 1292);
	btnChainAlways = AlignElementWithParent(env->addButton(Scale(205, 88, 295, 120), 0, BUTTON_CHAIN_ALWAYS, gDataManager->GetSysString(1293).data()));
	defaultStrings.emplace_back(btnChainAlways, 1293);
	btnChainWhenAvail = AlignElementWithParent(env->addButton(Scale(205, 126, 295, 158), 0, BUTTON_CHAIN_WHENAVAIL, gDataManager->GetSysString(1294).data()));
	defaultStrings.emplace_back(btnChainWhenAvail, 1294);
	btnChainIgnore->setIsPushButton(true);
	btnChainAlways->setIsPushButton(true);
	btnChainWhenAvail->setIsPushButton(true);
	btnChainIgnore->setVisible(false);
	btnChainAlways->setVisible(false);
	btnChainWhenAvail->setVisible(false);
	//shuffle
	btnShuffle = AlignElementWithParent(env->addButton(Scale(0, 0, 50, 20), wPhase, BUTTON_CMD_SHUFFLE, gDataManager->GetSysString(1307).data()));
	defaultStrings.emplace_back(btnShuffle, 1307);
	btnShuffle->setVisible(false);
	//cancel or finish
	btnCancelOrFinish = AlignElementWithParent(env->addButton(Scale(205, 164, 295, 196), 0, BUTTON_CANCEL_OR_FINISH, gDataManager->GetSysString(1295).data()));
	defaultStrings.emplace_back(btnCancelOrFinish, 1295);
	btnCancelOrFinish->setVisible(false);
	//leave/surrender/exit
	btnLeaveGame = AlignElementWithParent(env->addButton(Scale(205, 12, 295, 44), 0, BUTTON_LEAVE_GAME, L""));
	btnLeaveGame->setVisible(false);
	//restart single
	btnRestartSingle = AlignElementWithParent(env->addButton(Scale(205, 12, 295, 44), 0, BUTTON_RESTART_SINGLE, gDataManager->GetSysString(1366).data()));
	defaultStrings.emplace_back(btnRestartSingle, 1366);
	btnRestartSingle->setVisible(false);

	ApplyDuelBtnStyle(btnSpectatorSwap);
	ApplyDuelBtnStyle(btnChainIgnore);
	ApplyDuelBtnStyle(btnChainAlways);
	ApplyDuelBtnStyle(btnChainWhenAvail);
	ApplyDuelBtnStyle(btnShuffle);
	ApplyDuelBtnStyle(btnCancelOrFinish);
	ApplyDuelBtnStyle(btnLeaveGame);
	ApplyDuelBtnStyle(btnRestartSingle);
	//tip
	stTip = env->addStaticText(L"", Scale(0, 0, 150, 150), false, true, 0, -1, true);
	stTip->setBackgroundColor(skin::DUELFIELD_TOOLTIP_TEXT_BACKGROUND_COLOR_VAL);
	if(textFont) stTip->setOverrideFont(textFont);
	tmp_color = skin::DUELFIELD_TOOLTIP_TEXT_COLOR_VAL;
	if(tmp_color != 0)
		stTip->setOverrideColor(tmp_color);
	stTip->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stTip->setVisible(false);
	//tip for cards in select / display list
	stCardListTip = env->addStaticText(L"", Scale(0, 0, 150, 150), false, true, wCardSelect, TEXT_CARD_LIST_TIP, true);
	stCardListTip->setBackgroundColor(skin::DUELFIELD_TOOLTIP_TEXT_BACKGROUND_COLOR_VAL);
	if(tmp_color != 0)
		stCardListTip->setOverrideColor(tmp_color);
	stCardListTip->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stCardListTip->setVisible(false);
	device->setEventReceiver(&menuHandler);
	if(!gSoundManager->IsUsable()) {
		tabSettings.DisableAudio();
		gSettings.DisableAudio();
	}

	//server lobby
	wRoomListPlaceholder = env->addStaticText(L"", Scale(1, 1, 1024 - 1, 640), false, false, 0, -1, false);
	//wRoomListPlaceholder->setAlignment(EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT);
	wRoomListPlaceholder->setVisible(false);

	auto roomlistcolor = skin::ROOMLIST_TEXTS_COLOR_VAL;

	// Semi-dark translucent panels for Title, Bloque 1 and Bloque 2 matching Lobby/Aventura
	pnlRoomListTitle = env->addStaticText(L"", Scale(10, 6, 1014, 36), true, false, wRoomListPlaceholder, -1, true);
	pnlRoomListTitle->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));
	pnlRoomListTitle->setVisible(false);

	stRoomListTitle = env->addStaticText(L"SALAS DE DUELO ANI DIMENSION", Scale(10, 6, 1014, 36), false, false, wRoomListPlaceholder);
	stRoomListTitle->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	stRoomListTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont)
		stRoomListTitle->setOverrideFont(loginTitleFont);

	stRoomListDesc = env->addStaticText(L"Lobby multijugador online. Crea o \u00FAnete a salas de duelo PvP o partidas clasificatorias.", Scale(10, 6, 1014, 36), false, false, wRoomListPlaceholder);
	stRoomListDesc->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	stRoomListDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginDescFont)
		stRoomListDesc->setOverrideFont(loginDescFont);
	stRoomListDesc->setVisible(false);
	btnRoomListHelp = env->addButton(irr::core::recti(0, 0, 34, 34), wRoomListPlaceholder, BUTTON_ROOM_LIST_HELP, L"?");
	if(loginCardDescFont) btnRoomListHelp->setOverrideFont(loginCardDescFont);

	pnlRoomBlock1 = env->addStaticText(L"", Scale(10, 42, 320, 142), true, false, wRoomListPlaceholder, -1, true);
	pnlRoomBlock1->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));

	pnlRoomBlock2 = env->addStaticText(L"", Scale(328, 42, 880, 142), true, false, wRoomListPlaceholder, -1, true);
	pnlRoomBlock2->setBackgroundColor(irr::video::SColor(185, 10, 15, 28));

	//server choice dropdownlist
	stRoomServerLbl = env->addStaticText(gDataManager->GetSysString(2041).data(), Scale(10, 30, 110, 50), false, false, wRoomListPlaceholder, -1, false); // 2041 = Server:
	defaultStrings.emplace_back(stRoomServerLbl, 2041);
	stRoomServerLbl->setOverrideColor(roomlistcolor);
	serverChoice = AddComboBox(env, Scale(90, 25, 385, 50), wRoomListPlaceholder, SERVER_CHOICE);

	//online nickname -> Usuario:
	stRoomUserLbl = env->addStaticText(L"Usuario:", Scale(10, 60, 110, 80), false, false, wRoomListPlaceholder, -1, false);
	stRoomUserLbl->setOverrideColor(roomlistcolor);
	ebNickNameOnline = env->addEditBox(gGameConfig->nickname.data(), Scale(90, 55, 275, 80), true, wRoomListPlaceholder, EDITBOX_NICKNAME);

	//host online game button -> Crear Sala (posicionado abajo en ResizeRoomListScreen)
	btnCreateHost2 = env->addButton(irr::core::recti(0, 0, 100, 36), wRoomListPlaceholder, BUTTON_CREATE_HOST2, L"Crear Sala");
	ApplyDuelBtnStyle(btnCreateHost2);
	if(loginUiFont) btnCreateHost2->setOverrideFont(loginUiFont);

	//filter dropdowns
	cbFilterRule = AddComboBox(env, Scale(392, 25, 532, 50), wRoomListPlaceholder, CB_FILTER_ALLOWED_CARDS);
	//cbFilterMatchMode = AddComboBox(env, Scale(392, 55, 532, 80), wRoomListPlaceholder, CB_FILTER_MATCH_MODE);
	cbFilterBanlist = AddComboBox(env, Scale(392, 85, 532, 110), wRoomListPlaceholder, CB_FILTER_BANLIST);

	RefreshLFLists();
	ReloadCBFilterRule();

	/*cbFilterMatchMode->addItem(epro::format(L"[{}]", gDataManager->GetSysString(1227)).data());
	cbFilterMatchMode->addItem(gDataManager->GetSysString(1244).data());
	cbFilterMatchMode->addItem(gDataManager->GetSysString(1245).data());
	cbFilterMatchMode->addItem(gDataManager->GetSysString(1246).data());*/
	//Scale(392, 55, 532, 80)
	ebOnlineTeam1 = env->addEditBox(L"0", Scale(140 + (392 - 140), 55, 170 + (392 - 140), 80), true, wRoomListPlaceholder, EDITBOX_TEAM_COUNT);
	ebOnlineTeam1->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stVersus = env->addStaticText(gDataManager->GetSysString(1380).data(), Scale(175 + (392 - 140), 55, 195 + (392 - 140), 80), true, false, wRoomListPlaceholder);
	defaultStrings.emplace_back(stVersus, 1380);
	stVersus->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stVersus->setOverrideColor(roomlistcolor);
	ebOnlineTeam2 = env->addEditBox(L"0", Scale(200 + (392 - 140), 55, 230 + (392 - 140), 80), true, wRoomListPlaceholder, EDITBOX_TEAM_COUNT);
	ebOnlineTeam2->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stBestof = env->addStaticText(gDataManager->GetSysString(1381).data(), Scale(235 + (392 - 140), 55, 280 + (392 - 140), 80), true, false, wRoomListPlaceholder);
	defaultStrings.emplace_back(stBestof, 1381);
	stBestof->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stBestof->setOverrideColor(roomlistcolor);
	ebOnlineBestOf = env->addEditBox(L"0", Scale(285 + (392 - 140), 55, 315 + (392 - 140), 80), true, wRoomListPlaceholder, EDITBOX_NUMERIC);
	ebOnlineBestOf->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnFilterRelayMode = env->addButton(Scale(325 + (392 - 140), 55, 370 + (392 - 140), 80), wRoomListPlaceholder, BUTTON_FILTER_RELAY, gDataManager->GetSysString(1247).data());
	defaultStrings.emplace_back(btnFilterRelayMode, 1247);
	btnFilterRelayMode->setIsPushButton(true);

	//filter rooms textbox
	ebRoomNameText = env->addStaticText(gDataManager->GetSysString(2021).data(), Scale(572, 30, 682, 50), false, false, wRoomListPlaceholder); //2021 = Filter:
	defaultStrings.emplace_back(ebRoomNameText, 2021);
	ebRoomNameText->setOverrideColor(roomlistcolor);
	ebRoomName = env->addEditBox(L"", Scale(642, 25, 782, 50), true, wRoomListPlaceholder, EDIT_ONLINE_ROOM_NAME); //filter textbox
	ebRoomName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);

	//show locked rooms checkbox
	chkShowPassword = irr::gui::CGUICustomCheckBox::addCustomCheckBox(true, env, Scale(642, 55, 1024, 80), wRoomListPlaceholder, CHECK_SHOW_LOCKED_ROOMS, gDataManager->GetSysString(1994).data());
	defaultStrings.emplace_back(chkShowPassword, 1994);
	((irr::gui::CGUICustomCheckBox*)chkShowPassword)->setColor(roomlistcolor);

	//show active rooms checkbox
	chkShowActiveRooms = irr::gui::CGUICustomCheckBox::addCustomCheckBox(true, env, Scale(642, 85, 1024, 110), wRoomListPlaceholder, CHECK_SHOW_ACTIVE_ROOMS, gDataManager->GetSysString(1985).data());
	defaultStrings.emplace_back(chkShowActiveRooms, 1985);
	((irr::gui::CGUICustomCheckBox*)chkShowActiveRooms)->setColor(roomlistcolor);

	//show all rooms in a table
	roomListTable = irr::gui::CGUICustomTable::addCustomTable(env, Resize(1, 118, 1022, 550), wRoomListPlaceholder, TABLE_ROOMLIST, true);
	roomListTable->setResizableColumns(true);
	//roomListTable->setAlignment(EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT);
	roomListTable->addColumn(L" ");//lock
	roomListTable->addColumn(gDataManager->GetSysString(1225).data());//Allowed Cards:
	roomListTable->addColumn(gDataManager->GetSysString(1227).data());//Duel Mode:
	roomListTable->addColumn(gDataManager->GetSysString(1236).data());//master rule
	roomListTable->addColumn(gDataManager->GetSysString(1226).data());//Forbidden List:
	roomListTable->addColumn(gDataManager->GetSysString(2030).data());//Players:
	roomListTable->addColumn(gDataManager->GetSysString(2024).data());//Notes:
	roomListTable->addColumn(gDataManager->GetSysString(1988).data());//Status
	roomListTable->setColumnWidth(0, Scale(30));  // lock
	roomListTable->setColumnWidth(1, Scale(110)); // Allowed Cards:
	roomListTable->setColumnWidth(2, Scale(150)); // Duel Mode:
	roomListTable->setColumnWidth(3, Scale(50));  // Master Rule
	roomListTable->setColumnWidth(4, Scale(130)); // Forbidden List:
	roomListTable->setColumnWidth(5, Scale(115)); // Players:
	roomListTable->setColumnWidth(6, Scale(355)); // Notes:
	roomListTable->setColumnWidth(7, Scale(60));  // Status
	roomListTable->setColumnOrdering(0, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(1, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(2, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(3, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(4, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(5, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(6, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);
	roomListTable->setColumnOrdering(7, irr::gui::EGCO_FLIP_ASCENDING_DESCENDING);

	// Action buttons (Refresh, Crear Sala, Unirse, Volver al Menu)
	btnLanRefresh2 = env->addButton(irr::core::recti(0, 0, 100, 36), wRoomListPlaceholder, BUTTON_LAN_REFRESH2, L"Actualizar");
	ApplyDuelBtnStyle(btnLanRefresh2);
	if(loginUiFont) btnLanRefresh2->setOverrideFont(loginUiFont);

	//server room password
	wRoomPassword = env->addWindow(Scale(357, 200, 667, 320), false, L"");
	wRoomPassword->getCloseButton()->setVisible(false);
	wRoomPassword->setVisible(false);
	wRoomPassword->setAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
 	tmpptr = env->addStaticText(gDataManager->GetSysString(2038).data(), Scale(20, 25, 290, 45), false, false, wRoomPassword);
	defaultStrings.emplace_back(tmpptr, 2038);
	ebRPName = env->addEditBox(L"", Scale(20, 50, 290, 70), true, wRoomPassword, -1);
	ebRPName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnRPYes = env->addButton(Scale(70, 80, 140, 105), wRoomPassword, BUTTON_ROOMPASSWORD_OK, gDataManager->GetSysString(1211).data());
	defaultStrings.emplace_back(btnRPYes, 1211);
	btnRPNo = env->addButton(Scale(170, 80, 240, 105), wRoomPassword, BUTTON_ROOMPASSWORD_CANCEL, gDataManager->GetSysString(1212).data());
	defaultStrings.emplace_back(btnRPNo, 1212);

	//join cancel buttons
	btnJoinHost2 = env->addButton(irr::core::recti(0, 0, 100, 36), wRoomListPlaceholder, BUTTON_JOIN_HOST2, L"Unirse");
	ApplyDuelBtnStyle(btnJoinHost2);
	if(loginUiFont) btnJoinHost2->setOverrideFont(loginUiFont);
	btnJoinCancel2 = env->addButton(irr::core::recti(0, 0, 100, 36), wRoomListPlaceholder, BUTTON_JOIN_CANCEL2, L"Volver al Men\u00FA");
	ApplyDuelBtnStyle(btnJoinCancel2);
	if(loginUiFont) btnJoinCancel2->setOverrideFont(loginUiFont);
	btnJoinHost2->setAlignment(irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT);
	btnJoinCancel2->setAlignment(irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT);


	//load server(s)
	LoadServers();
	ResizeRoomListScreen();
	fpsCounter = env->addStaticText(L"", Scale(950, 620, 1024, 640), false, false);
	fpsCounter->setOverrideColor(skin::FPS_TEXT_COLOR_VAL);
	fpsCounter->setVisible(gGameConfig->showFPS);
	fpsCounter->setTextRestrainedInside(false);
#if EDOPRO_ANDROID || EDOPRO_IOS
	fpsCounter->setTextAlignment(irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_LOWERRIGHT);
#else
	fpsCounter->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_LOWERRIGHT);
#endif
	//update window
	updateWindow = env->addWindow(Scale(490, 200, 840, 340), true, L"");
	updateWindow->getCloseButton()->setVisible(false);
	updateWindow->setVisible(false);
	updateWindow->setDrawTitlebar(false);
	updateProgressText = env->addStaticText(L"", Scale(5, 5, 345, 90), false, true, updateWindow);
	updateProgressTop = new IProgressBar(env, Scale(5, 60, 335, 85), -1, updateWindow);
	updateProgressTop->addBorder(1);
	updateProgressTop->setProgress(0);
	updateProgressTop->setVisible(false);
	updateProgressTop->drop();
	updateSubprogressText = env->addStaticText(L"", Scale(5, 90, 345, 110), false, true, updateWindow);
	updateProgressBottom = new IProgressBar(env, Scale(5, 115, 335, 130), -1, updateWindow);
	updateProgressBottom->addBorder(1);
	updateProgressBottom->setProgress(0);
	updateProgressBottom->drop();

	Utils::CreateResourceFolders();

	LoadGithubRepositories();
	if(LoadCore()) {
		(void)0;
	}
#ifdef YGOPRO_BUILD_DLL
	else {
		stMessage->setText(gDataManager->GetSysString(1430).data());
		PopupElement(wMessage);
	}
#endif
	btnSingleMode->setEnabled(coreloaded);
	btnCreateHost->setEnabled(coreloaded);
	btnHandTest->setEnabled(coreloaded);
	btnHandTestSettings->setEnabled(coreloaded);
	stHandTestSettings->setEnabled(coreloaded);
	RefreshUICoreVersion();
	ApplySkin(EPRO_TEXT(""), true);
	auto selectedLocale = gSettings.cbCurrentLocale->getSelected();
	if(selectedLocale != 0)
		ApplyLocale(selectedLocale, true);

	ResizeLoginScreen();
	ResizeMainMenuScreen();
	if(wBtnSettings) wBtnSettings->setVisible(false);
	env->getRootGUIElement()->bringToFront(wLogin);
	env->setFocus(ebLoginUser ? static_cast<irr::gui::IGUIElement*>(ebLoginUser) : static_cast<irr::gui::IGUIElement*>(wLogin));
}

bool Game::LoadCore() {
	coreloaded = true;
#ifdef YGOPRO_BUILD_DLL
	coreJustLoaded = false;
	ocgcore = LoadOCGcore(Utils::GetWorkingDirectory());
	if(ocgcore){
		corename = L"./";
	} else {
		const auto path = epro::format(EPRO_TEXT("{}/expansions/"), Utils::GetWorkingDirectory());
		ocgcore = LoadOCGcore(path);
		if(ocgcore)
			corename = L"./expansions/";
	}
	coreloaded = ocgcore != nullptr;
	if(gRepoManager->IsReadOnly())
		LoadCoreFromRepos();
#endif
	return coreloaded;
}

#ifdef YGOPRO_BUILD_DLL
void Game::LoadCoreFromRepos() {
	if(cores_to_load.empty() || gRepoManager->GetUpdatingReposNumber() > 0)
		return;
	for(auto& path : cores_to_load) {
		void* ncore = ChangeOCGcore(Utils::GetWorkingDirectory() + path, ocgcore);
		if(!ncore)
			continue;
		corename = Utils::ToUnicodeIfNeeded(path);
		coreJustLoaded = true;
		ocgcore = ncore;
		if(!coreloaded) {
			coreloaded = true;
			btnSingleMode->setEnabled(true);
			btnCreateHost->setEnabled(true);
			btnHandTest->setEnabled(true);
			btnHandTestSettings->setEnabled(true);
			stHandTestSettings->setEnabled(true);
		}
		break;
	}
	cores_to_load.clear();
}
#endif

static constexpr std::pair<epro::wstringview, irr::video::E_DRIVER_TYPE> supported_graphic_drivers[]{
	{ L"Default"sv, irr::video::EDT_COUNT},
#if !EDOPRO_ANDROID && !EDOPRO_IOS
	{ L"OpenGL"sv, irr::video::EDT_OPENGL },
#endif
#if EDOPRO_WINDOWS
	{ L"Direct3D 9"sv, irr::video::EDT_DIRECT3D9},
#if (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
	{ L"Direct3D 9on12"sv, irr::video::EDT_DIRECT3D9_ON_12},
#endif
#endif
#if !EDOPRO_MACOS && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
	{ L"OpenGL ES 1"sv, irr::video::EDT_OGLES1 },
	{ L"OpenGL ES 2"sv, irr::video::EDT_OGLES2 },
#endif
};

void Game::PopulateGameHostWindows() {
	//create host (ventana amplia y limpia sin pestanas extras)
	wtcCreateHost = irr::gui::CGUIWindowedTabControl::addCGUIWindowedTabControl(env, Scale(260, 75, 764, 515), L"Configuraci\u00F3n Sala Duelos", TAB_CONTROL_CREATE_HOST);

	wCreateHost = wtcCreateHost->getWindow();
	wCreateHost->getCloseButton()->setVisible(false);
	wCreateHost->setVisible(false);

	{
		auto tDuelSettings = wtcCreateHost->addTab(L"");
		if(wtcCreateHost->getTabControl())
			wtcCreateHost->getTabControl()->setTabHeight(0);

		defaultStrings.emplace_back(env->addStaticText(gDataManager->GetSysString(1226).data(), Scale(18, 12, 150, 32), false, false, tDuelSettings), 1226);
		cbHostLFList = AddComboBox(env, Scale(155, 8, 480, 33), tDuelSettings, COMBOBOX_HOST_LFLIST);
		defaultStrings.emplace_back(env->addStaticText(gDataManager->GetSysString(1225).data(), Scale(18, 42, 150, 62), false, false, tDuelSettings), 1225);
		cbRule = AddComboBox(env, Scale(155, 38, 480, 63), tDuelSettings);
		ReloadCBRule();
				{
			irr::s32 todoIdx = 2;
			for(irr::u32 i = 0; i < cbRule->getItemCount(); ++i) {
				std::wstring nm(cbRule->getItem(i));
				if(nm.find(L"Todo se Vale") != std::wstring::npos || nm.find(L"Anything Goes") != std::wstring::npos) { todoIdx = (irr::s32)i; break; }
			}
			if(todoIdx < (irr::s32)cbRule->getItemCount()) cbRule->setSelected(todoIdx);
			cbRule->setEnabled(false);
		}

		defaultStrings.emplace_back(env->addStaticText(gDataManager->GetSysString(1227).data(), Scale(18, 72, 150, 92), false, false, tDuelSettings), 1227);
#define WStr(i) epro::to_wstring<int>(i).data()
		ebTeam1 = env->addEditBox(WStr(gGameConfig->team1count), Scale(155, 68, 188, 93), true, tDuelSettings, EDITBOX_TEAM_COUNT);
		ebTeam1->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		auto vsstring = env->addStaticText(gDataManager->GetSysString(1380).data(), Scale(192, 68, 214, 93), false, false, tDuelSettings);
		defaultStrings.emplace_back(vsstring, 1380);
		vsstring->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		ebTeam2 = env->addEditBox(WStr(gGameConfig->team2count), Scale(218, 68, 251, 93), true, tDuelSettings, EDITBOX_TEAM_COUNT);
		ebTeam2->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		vsstring = env->addStaticText(gDataManager->GetSysString(1381).data(), Scale(258, 68, 322, 93), false, false, tDuelSettings);
		defaultStrings.emplace_back(vsstring, 1381);
		vsstring->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
		ebBestOf = env->addEditBox(WStr(gGameConfig->bestOf), Scale(325, 68, 360, 93), true, tDuelSettings, EDITBOX_NUMERIC);
		ebBestOf->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		btnRelayMode = env->addButton(Scale(372, 68, 480, 93), tDuelSettings, -1, gDataManager->GetSysString(1247).data());
		defaultStrings.emplace_back(btnRelayMode, 1247);
		btnRelayMode->setIsPushButton(true);
		btnRelayMode->setPressed(gGameConfig->relayDuel);

		defaultStrings.emplace_back(env->addStaticText(gDataManager->GetSysString(1237).data(), Scale(18, 102, 150, 122), false, false, tDuelSettings), 1237);
		ebTimeLimit = env->addEditBox(WStr(gGameConfig->timeLimit), Scale(155, 98, 225, 123), true, tDuelSettings, EDITBOX_NUMERIC);
		ebTimeLimit->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		defaultStrings.emplace_back(env->addStaticText(gDataManager->GetSysString(1236).data(), Scale(240, 102, 295, 122), false, false, tDuelSettings), 1236);
		cbDuelRule = AddComboBox(env, Scale(300, 98, 480, 123), tDuelSettings, COMBOBOX_DUEL_RULE);
		cbDuelRule->setEnabled(false);

		env->addStaticText(L"Tipo de Duelo:", Scale(18, 132, 150, 152), false, false, tDuelSettings);
		cbHostDuelType = AddComboBox(env, Scale(155, 128, 390, 153), tDuelSettings);
		cbHostDuelType->addItem(L"Amistoso (Sin premios)", 0);
		cbHostDuelType->addItem(L"Ranked (Con EXP/SS)", 1);
		cbHostDuelType->setSelected(1);
		try {
			auto tCfg = FetchAdventureApi("/api/torneos/config", "");
			if (tCfg.value("torneoHabilitado", false)) {
				cbHostDuelType->addItem(L"Torneo (Oficial)", 2);
			}
		} catch (...) {}
		try {
			auto uCfg = FetchAdventureApi("/api/unlimited/config", "");
			dueloSinLimiteActivo = uCfg.value("dueloSinLimiteActivo", false);
			if (dueloSinLimiteActivo) {
				cbHostDuelType->addItem(L"Duelo Sin L\u00EDmite (Sin premios)", 3);
			}
			if (btnLobbyUnlimitedDeck) btnLobbyUnlimitedDeck->setVisible(dueloSinLimiteActivo);
		} catch (...) {}

		env->addStaticText(L"Nivel M\u00EDn / M\u00E1x:", Scale(18, 162, 150, 182), false, false, tDuelSettings);
		ebHostMinLevel = env->addEditBox(L"1", Scale(155, 158, 215, 183), true, tDuelSettings, EDITBOX_NUMERIC);
		ebHostMinLevel->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		env->addStaticText(L"a", Scale(220, 162, 236, 182), false, false, tDuelSettings)->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		ebHostMaxLevel = env->addEditBox(L"300", Scale(240, 158, 300, 183), true, tDuelSettings, EDITBOX_NUMERIC);
		ebHostMaxLevel->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);

		// Opciones internas ocultas con valores por defecto intactos
		chkNoShuffleDeck = env->addCheckBox(gGameConfig->noShuffleDeck, Scale(0, 0, 1, 1), tDuelSettings, DONT_SHUFFLE_DECK, L"");
		chkNoShuffleDeck->setVisible(false);
		menuHandler.MakeElementSynchronized(chkNoShuffleDeck);
		chkTcgRulings = env->addCheckBox(duel_param & DUEL_TCG_SEGOC_NONPUBLIC, Scale(0, 0, 1, 1), tDuelSettings, TCG_SEGOC_NONPUBLIC, L"");
		chkTcgRulings->setVisible(false);
		chkNoCheckDeckContent = env->addCheckBox(false, Scale(0, 0, 1, 1), tDuelSettings, DONT_CHECK_DECK_CONTENT, L"");
		chkNoCheckDeckContent->setVisible(false);
		menuHandler.MakeElementSynchronized(chkNoCheckDeckContent);
		chkNoCheckDeckSize = env->addCheckBox(false, Scale(0, 0, 1, 1), tDuelSettings, DONT_CHECK_DECK_SIZE, L"");
		chkNoCheckDeckSize->setVisible(false);
		menuHandler.MakeElementSynchronized(chkNoCheckDeckSize);

		ebStartLP = env->addEditBox(WStr(gGameConfig->startLP), Scale(0, 0, 1, 1), true, tDuelSettings, EDITBOX_NUMERIC);
		ebStartLP->setVisible(false);
		ebStartHand = env->addEditBox(WStr(gGameConfig->startHand), Scale(0, 0, 1, 1), true, tDuelSettings, EDITBOX_NUMERIC);
		ebStartHand->setVisible(false);
		ebDrawCount = env->addEditBox(WStr(gGameConfig->drawCount), Scale(0, 0, 1, 1), true, tDuelSettings, EDITBOX_NUMERIC);
		ebDrawCount->setVisible(false);

		// Filtro de Cartas por tipo (visible y ordenado con checks)
		forbiddentypes = gGameConfig->lastDuelForbidden;
		env->addStaticText(L"Filtro de Cartas por tipo:", Scale(18, 192, 260, 212), false, false, tDuelSettings);
		static constexpr uint32_t limits[]{ TYPE_FUSION, TYPE_SYNCHRO, TYPE_XYZ, TYPE_PENDULUM, TYPE_LINK };
		static constexpr int limitStrIds[]{ 1056, 1063, 1073, 1074, 1076 };
		for(int i = 0; i < 5; ++i) {
			int col = i % 3;
			int row = i / 3;
			int x1 = 18 + col * 155;
			int y1 = 214 + row * 24;
			chkTypeLimit[i] = env->addCheckBox(forbiddentypes & limits[i], Scale(x1, y1, x1 + 150, y1 + 20), tDuelSettings, -1,
				epro::sprintf(gDataManager->GetSysString(1627), gDataManager->GetSysString(limitStrIds[i])).data());
		}

		auto hostNameLbl = env->addStaticText(gDataManager->GetSysString(1234).data(), Scale(18, 276, 150, 296), false, false, tDuelSettings);
		defaultStrings.emplace_back(hostNameLbl, 1234);
		hostNameLbl->setVisible(false);
		ebServerName = env->addEditBox(gGameConfig->gamename.data(), Scale(155, 272, 345, 297), true, tDuelSettings);
		ebServerName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		ebServerName->setVisible(false);
		btnRuleCards = env->addButton(Scale(0, 0, 1, 1), tDuelSettings, BUTTON_RULE_CARDS, L"");
		btnRuleCards->setVisible(false);
		btnRuleCards->setEnabled(false);

		defaultStrings.emplace_back(env->addStaticText(gDataManager->GetSysString(1235).data(), Scale(18, 276, 150, 296), false, false, tDuelSettings), 1235);
		ebServerPass = env->addEditBox(L"", Scale(155, 272, 345, 297), true, tDuelSettings);
		ebServerPass->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);

		btnHostConfirm = env->addButton(Scale(365, 280, 480, 312), tDuelSettings, BUTTON_HOST_CONFIRM, gDataManager->GetSysString(1211).data());
		defaultStrings.emplace_back(btnHostConfirm, 1211);
		btnHostCancel = env->addButton(Scale(365, 322, 480, 354), tDuelSettings, BUTTON_HOST_CANCEL, gDataManager->GetSysString(1212).data());
		defaultStrings.emplace_back(btnHostCancel, 1212);

		stHostPort = env->addStaticText(gDataManager->GetSysString(1238).data(), Scale(18, 336, 150, 356), false, false, tDuelSettings);
		defaultStrings.emplace_back(stHostPort, 1238);
		ebHostPort = env->addEditBox(gGameConfig->serverport.data(), Scale(155, 332, 345, 357), true, tDuelSettings, EDITBOX_PORT_BOX);
		ebHostPort->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stHostNotes = env->addStaticText(gDataManager->GetSysString(2024).data(), Scale(18, 336, 150, 356), false, false, tDuelSettings);
		defaultStrings.emplace_back(stHostNotes, 2024);
		stHostNotes->setVisible(false);
		ebHostNotes = env->addEditBox(L"", Scale(155, 332, 345, 357), true, tDuelSettings);
		ebHostNotes->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		ebHostNotes->setVisible(false);

		wRules = env->addWindow(Scale(630, 100, 1000, 310), false, L"");
		wRules->getCloseButton()->setVisible(false);
		wRules->setDrawTitlebar(false);
		wRules->setDraggable(true);
		wRules->setVisible(false);
		btnRulesOK = env->addButton(Scale(135, 175, 235, 200), wRules, BUTTON_RULE_OK, gDataManager->GetSysString(1211).data());
		defaultStrings.emplace_back(btnRulesOK, 1211);
		for(int i = 0, str = 1132; i < static_cast<int>(sizeofarr(chkRules)); ++str) {
			chkRules[i] = env->addCheckBox(false, Scale(10 + (i % 2) * 150, 10 + (i / 2) * 20, 200 + (i % 2) * 120, 30 + (i / 2) * 20), wRules, CHECKBOX_EXTRA_RULE, gDataManager->GetSysString(str).data());
			defaultStrings.emplace_back(chkRules[i], str);
			++i;
		}
		extra_rules = gGameConfig->lastExtraRules;
		UpdateExtraRules(true);
	}

	{
		// Pestana Deck Options oculta (conserva valores por defecto intactos)
		auto tDeckSettings = env->addTab(Scale(0, 0, 1, 1), wCreateHost, -1);
		tDeckSettings->setVisible(false);
		irr::s32 cur_y = 15;
		constexpr auto y_incr = 30;
		auto GetNextRect = [&cur_y, y_incr, this] {
			auto cur = cur_y;
			cur_y += y_incr;
			return Scale<irr::s32>(20, cur, 360, cur + 25);
		};
		auto GetCurrentRectWithXOffset = [&cur_y, this](irr::s32 x1, irr::s32 x2) {
			return Scale<irr::s32>(x1, cur_y, x2, cur_y + 25);
		};

		chkNoShuffleDeckSecondary = env->addCheckBox(gGameConfig->noShuffleDeck, GetNextRect(), tDeckSettings, DONT_SHUFFLE_DECK, gDataManager->GetSysString(1230).data());
		menuHandler.MakeElementSynchronized(chkNoShuffleDeckSecondary);
		chkNoCheckDeckContentSecondary = env->addCheckBox(false, GetNextRect(), tDeckSettings, DONT_CHECK_DECK_CONTENT, gDataManager->GetSysString(1229).data());
		menuHandler.MakeElementSynchronized(chkNoCheckDeckContentSecondary);
		chkNoCheckDeckSizeSecondary = env->addCheckBox(false, GetNextRect(), tDeckSettings, DONT_CHECK_DECK_SIZE, gDataManager->GetSysString(12113).data());
		menuHandler.MakeElementSynchronized(chkNoCheckDeckSizeSecondary);

#define ADD_DECK_SIZE_CHECKBOXES(deck) do { \
		eb##deck##Min = env->addEditBox(WStr(gGameConfig->min##deck##DeckSize), GetCurrentRectWithXOffset(310, 360), true, tDeckSettings, EDITBOX_NUMERIC); \
		cur_y += y_incr; \
		eb##deck##Max = env->addEditBox(WStr(gGameConfig->max##deck##DeckSize), GetCurrentRectWithXOffset(310, 360), true, tDeckSettings, EDITBOX_NUMERIC); \
		cur_y += y_incr; \
	} while(0)
		ADD_DECK_SIZE_CHECKBOXES(Main);
		ADD_DECK_SIZE_CHECKBOXES(Extra);
		ADD_DECK_SIZE_CHECKBOXES(Side);
#undef ADD_DECK_SIZE_CHECKBOXES
	}

	{
		// Pestana Reglas Custom oculta (conserva valores por defecto intactos)
		auto tCustomRules = env->addTab(Scale(0, 0, 1, 1), wCreateHost, -1);
		tCustomRules->setVisible(false);
		auto crPanel = tCustomRules;
		int spacingL = 0;
		auto rectsize = [&spacingL, this]() {
			auto ret = Scale(10, spacingL * 20, 680, 20 + spacingL * 20);
			spacingL++;
			return ret;
		};
		for(auto i = 0u; i < sizeofarr(chkCustomRules); ++i) {
			bool set = false;
			if(i == 19)
				set = duel_param & DUEL_USE_TRAPS_IN_NEW_CHAIN;
			else if(i == 20)
				set = duel_param & DUEL_6_STEP_BATLLE_STEP;
			else if(i == 21)
				set = duel_param & DUEL_TRIGGER_WHEN_PRIVATE_KNOWLEDGE;
			else if(i > 21)
				set = duel_param & 0x100ULL << (i - 3);
			else
				set = duel_param & 0x100ULL << i;
			chkCustomRules[i] = env->addCheckBox(set, rectsize(), crPanel, CHECKBOX_OBSOLETE + i, gDataManager->GetSysString(1631 + i).data());
		}

		UpdateDuelParam();
	}

	//host(single) - Sala de duelo amplia y organizada (3 columnas + avatares grandes + VIP + Clan)
	wHostPrepare = env->addWindow(Scale(48, 22, 976, 618), false, L"");
	wHostPrepare->setText(L"");
	wHostPrepare->getCloseButton()->setVisible(false);
	wHostPrepare->setVisible(false);
	wHostPrepareR = env->addWindow(Scale(0, 0, 1, 1), false, L"");
	wHostPrepareR->getCloseButton()->setVisible(false);
	wHostPrepareR->setVisible(false);
	wHostPrepareL = env->addWindow(Scale(0, 0, 1, 1), false, L"");
	wHostPrepareL->getCloseButton()->setVisible(false);
	wHostPrepareL->setVisible(false);
	stHostPrepRuleR = irr::gui::CGUICustomText::addCustomText(L"", false, env, wHostPrepareR, -1, Scale(0, 0, 1, 1));
	stHostPrepRuleL = irr::gui::CGUICustomText::addCustomText(L"", false, env, wHostPrepareL, -1, Scale(0, 0, 1, 1));

	// Top: Titulo Sala de Duelo + Configuracion a TODO EL ANCHO en 3 columnas
	stHostPrepTitle = env->addStaticText(L"SALA DE DUELO", Scale(15, 22, 913, 46), false, false, wHostPrepare);
	stHostPrepTitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stHostPrepTitle->setOverrideColor(irr::video::SColor(255, 255, 215, 60));
	if(loginUiFont)
		stHostPrepTitle->setOverrideFont(loginUiFont);

	pnlHostPrepRules = env->addStaticText(L"", Scale(15, 48, 913, 198), true, false, wHostPrepare, -1, true);
	pnlHostPrepRules->setBackgroundColor(irr::video::SColor(215, 12, 16, 28));

	stHostPrepRule = irr::gui::CGUICustomText::addCustomText(L"", false, env, wHostPrepare, -1, Scale(24, 54, 314, 194));
	stHostPrepRule->setWordWrap(true);
	stHostPrepRule->setOverrideColor(irr::video::SColor(255, 190, 225, 255));

	stHostPrepRule2 = irr::gui::CGUICustomText::addCustomText(L"", false, env, wHostPrepare, -1, Scale(322, 54, 612, 194));
	stHostPrepRule2->setWordWrap(true);
	stHostPrepRule2->setOverrideColor(irr::video::SColor(255, 253, 230, 138));

	stHostPrepRule3 = irr::gui::CGUICustomText::addCustomText(L"", false, env, wHostPrepare, -1, Scale(620, 54, 904, 194));
	stHostPrepRule3->setWordWrap(true);
	stHostPrepRule3->setOverrideColor(irr::video::SColor(255, 252, 165, 165));

	// Fila de Deck y Botones principales
	stDeckSelect = env->addStaticText(gDataManager->GetSysString(1254).data(), Scale(15, 212, 130, 234), false, false, wHostPrepare);
	defaultStrings.emplace_back(stDeckSelect, 1254);
	cbDeckSelect = AddComboBox(env, Scale(135, 208, 430, 236), wHostPrepare);
	cbDeckSelect->setMaxSelectionRows(10);
	btnHostPrepReady = env->addButton(Scale(445, 208, 590, 236), wHostPrepare, BUTTON_HP_READY, gDataManager->GetSysString(1218).data());
	defaultStrings.emplace_back(btnHostPrepReady, 1218);
	btnHostPrepNotReady = env->addButton(Scale(445, 208, 590, 236), wHostPrepare, BUTTON_HP_NOTREADY, gDataManager->GetSysString(1219).data());
	defaultStrings.emplace_back(btnHostPrepNotReady, 1219);
	btnHostPrepNotReady->setVisible(false);
	btnHostPrepStart = env->addButton(Scale(605, 208, 750, 236), wHostPrepare, BUTTON_HP_START, gDataManager->GetSysString(1215).data());
	defaultStrings.emplace_back(btnHostPrepStart, 1215);
	btnHostPrepCancel = env->addButton(Scale(765, 208, 913, 236), wHostPrepare, BUTTON_HP_CANCEL, gDataManager->GetSysString(1210).data());
	defaultStrings.emplace_back(btnHostPrepCancel, 1210);

	// Bottom: Izquierda Anfitriones | Derecha Invitados/Rivales
	stHostPrepTeamLeft = env->addStaticText(L"ANFITRIONES (EQUIPO 1)", Scale(15, 248, 455, 270), false, false, wHostPrepare);
	stHostPrepTeamLeft->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
	stHostPrepTeamRight = env->addStaticText(L"INVITADOS / RIVALES (EQUIPO 2)", Scale(475, 248, 913, 270), false, false, wHostPrepare);
	stHostPrepTeamRight->setOverrideColor(irr::video::SColor(255, 252, 165, 165));

	for(int i = 0; i < 6; ++i) {
		btnHostPrepKick[i] = env->addButton(Scale(15, 276 + i * 116, 37, 300 + i * 116), wHostPrepare, BUTTON_HP_KICK, L"X");
		imgHostPrepAvatar[i] = env->addImage(Scale(42, 276 + i * 116, 150, 384 + i * 116), wHostPrepare, true);
		imgHostPrepAvatar[i]->setScaleImage(true);
		imgHostPrepAvatar[i]->setUseAlphaChannel(true);
		imgHostPrepAvatar[i]->setVisible(false);
		stHostPrepDuelist[i] = env->addStaticText(L"", Scale(158, 276 + i * 116, 426, 384 + i * 116), true, true, wHostPrepare, -1, true);
		stHostPrepDuelist[i]->setBackgroundColor(irr::video::SColor(210, 14, 18, 28));
		stHostPrepDuelist[i]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		imgHostPrepFlag[i] = env->addImage(Scale(164, 282 + i * 116, 190, 300 + i * 116), wHostPrepare, true);
		imgHostPrepFlag[i]->setScaleImage(true);
		imgHostPrepFlag[i]->setVisible(false);
		stHostPrepName[i] = env->addStaticText(L"", Scale(196, 280 + i * 116, 338, 304 + i * 116), false, false, wHostPrepare);
		stHostPrepName[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		if(loginUiFont)
			stHostPrepName[i]->setOverrideFont(loginUiFont);
		stHostPrepName[i]->setVisible(false);
		imgHostPrepVip[i] = env->addImage(Scale(342, 279 + i * 116, 422, 305 + i * 116), wHostPrepare, true);
		imgHostPrepVip[i]->setScaleImage(true);
		imgHostPrepVip[i]->setUseAlphaChannel(true);
		imgHostPrepVip[i]->setVisible(false);
		chkHostPrepReady[i] = env->addCheckBox(false, Scale(432, 318 + i * 116, 456, 342 + i * 116), wHostPrepare, CHECKBOX_HP_READY, L"");
		chkHostPrepReady[i]->setEnabled(false);
	}

	// Esquina inferior derecha en una misma linea: Espectadores + Jugador + Espectador + Bot
	stHostPrepOB = env->addStaticText(epro::format(L"{} 0", gDataManager->GetSysString(1253)).data(), Scale(450, 556, 560, 580), false, false, wHostPrepare);
	defaultStrings.emplace_back(stHostPrepOB, 1253);
	btnHostPrepDuelist = env->addButton(Scale(568, 552, 678, 582), wHostPrepare, BUTTON_HP_DUELIST, gDataManager->GetSysString(1251).data());
	defaultStrings.emplace_back(btnHostPrepDuelist, 1251);
	btnHostPrepOB = env->addButton(Scale(686, 552, 796, 582), wHostPrepare, BUTTON_HP_OBSERVER, gDataManager->GetSysString(1252).data());
	defaultStrings.emplace_back(btnHostPrepOB, 1252);
	btnHostPrepWindBot = env->addButton(Scale(804, 552, 913, 582), wHostPrepare, BUTTON_HP_AI_TOGGLE, gDataManager->GetSysString(2050).data());
	defaultStrings.emplace_back(btnHostPrepWindBot, 2050);
	btnHostPrepWaPublish = env->addButton(Scale(15, 552, 195, 582), wHostPrepare, BUTTON_HP_WA_PUBLISH, L"Publicar en WhatsApp");
	btnHostPrepWaPublish->setVisible(false);
}

void Game::PopulateAIBotWindow() {
#if !EDOPRO_ANDROID && !EDOPRO_IOS
	static constexpr bool showWindbotArgs = true;
#else
	static constexpr bool showWindbotArgs = false;
#endif
	gBot.window = env->addWindow(Scale(750, 120, 960, showWindbotArgs ? 455 : 420), false, gDataManager->GetSysString(2051).data());
	defaultStrings.emplace_back(gBot.window, 2051);
	gBot.window->getCloseButton()->setVisible(false);
	gBot.window->setVisible(false);
	gBot.deckProperties = env->addStaticText(L"", Scale(10, 25, 200, 100), true, true, gBot.window);
	gBot.chkThrowRock = env->addCheckBox(gGameConfig->botThrowRock, Scale(10, 105, 200, 130), gBot.window, -1, gDataManager->GetSysString(2052).data());
	defaultStrings.emplace_back(gBot.chkThrowRock, 2052);
	gBot.chkMute = env->addCheckBox(gGameConfig->botMute, Scale(10, 135, 200, 160), gBot.window, -1, gDataManager->GetSysString(2053).data());
	defaultStrings.emplace_back(gBot.chkMute, 2053);
	gBot.cbBotDeck = AddComboBox(env, Scale(10, 165, 200, 190), gBot.window, COMBOBOX_BOT_DECK);
	gBot.stBotEngine = env->addStaticText(gDataManager->GetSysString(2082).data(), Scale(10, 195, 200, 220), false, false, gBot.window);
	defaultStrings.emplace_back(gBot.stBotEngine, 2082);
	gBot.cbBotEngine = AddComboBox(env, Scale(10, 225, 200, 250), gBot.window, COMBOBOX_BOT_ENGINE);
	gBot.btnAdd = env->addButton(Scale(10, 260, 200, 285), gBot.window, BUTTON_BOT_ADD, gDataManager->GetSysString(2054).data());
	defaultStrings.emplace_back(gBot.btnAdd, 2054);
	if(showWindbotArgs) {
		gBot.btnCommand = env->addButton(Scale(10, 295, 200, 320), gBot.window, BUTTON_BOT_COPY_COMMAND, gDataManager->GetSysString(12120).data());
		defaultStrings.emplace_back(gBot.btnCommand, 12120);
	}
}

static size_t NpcHttpCallback(void* contents, size_t size, size_t nmemb, void* userp) {
	size_t realsize = size * nmemb;
	auto buff = static_cast<std::string*>(userp);
	size_t prev_size = buff->size();
	buff->resize(prev_size + realsize);
	memcpy((char*)buff->data() + prev_size, contents, realsize);
	return realsize;
}

static std::string gCachedActiveApiHost = "";

static std::vector<std::string> GetCandidateApiHosts() {
	if(!gCachedActiveApiHost.empty()) {
		return { gCachedActiveApiHost };
	}
	return { "https://anidimension.online", "http://66.92.168.136:8080", "http://127.0.0.1:8080" };
}

static void OnApiHostSucceeded(const std::string& host) {
	if(gCachedActiveApiHost != host) {
		gCachedActiveApiHost = host;
	}
}

static std::wstring FormatThousandsDots(long long val) {
	std::wstring s = std::to_wstring(val);
	int n = (int)s.length() - 3;
	while(n > 0) {
		s.insert(n, L".");
		n -= 3;
	}
	return s;
}

static nlohmann::json FetchAdventureApi(const std::string& endpoint, const std::string& authToken = "") {
	std::string retrieved_data;
	auto curl_handle = curl_easy_init();
	if(!curl_handle)
		return {};
	struct curl_slist* headers = nullptr;
	if(!authToken.empty()) {
		headers = curl_slist_append(headers, ("Authorization: Bearer " + authToken).c_str());
		curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, headers);
	}
	auto hosts = GetCandidateApiHosts();
	for(const auto& host : hosts) {
		std::string apiUrl = host + endpoint;
		curl_easy_setopt(curl_handle, CURLOPT_URL, apiUrl.c_str());
		curl_easy_setopt(curl_handle, CURLOPT_FAILONERROR, 1L);
		curl_easy_setopt(curl_handle, CURLOPT_CONNECTTIMEOUT, 4L);
		curl_easy_setopt(curl_handle, CURLOPT_TIMEOUT, 15L);
		curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 0L);
		curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYHOST, 0L);
		curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
		curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, &retrieved_data);
		curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
		curl_easy_setopt(curl_handle, CURLOPT_NOPROXY, "*");
		curl_easy_setopt(curl_handle, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
		curl_easy_setopt(curl_handle, CURLOPT_ACCEPT_ENCODING, "");
		curl_easy_setopt(curl_handle, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(curl_handle, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
		curl_easy_setopt(curl_handle, CURLOPT_TCP_NODELAY, 1L);
		retrieved_data.clear();
		auto res = curl_easy_perform(curl_handle);
		if(res == CURLE_OK && !retrieved_data.empty()) {
			try {
				auto j = nlohmann::json::parse(retrieved_data);
				OnApiHostSucceeded(host);
				if(headers) curl_slist_free_all(headers);
				curl_easy_cleanup(curl_handle);
				return j;
			} catch(...) {}
		}
	}
	if(headers) curl_slist_free_all(headers);
	curl_easy_cleanup(curl_handle);
	return {};
}

static std::string SafeJsonStr(const nlohmann::json& obj, const char* key, const std::string& defVal = "") {
	if (obj.contains(key) && !obj[key].is_null()) {
		try {
			if (obj[key].is_string())
				return obj[key].get<std::string>();
		} catch(...) {}
	}
	return defVal;
}

static int SafeJsonInt(const nlohmann::json& obj, const char* key, int defVal = 0) {
	if (obj.contains(key) && !obj[key].is_null()) {
		try {
			if (obj[key].is_number())
				return obj[key].get<int>();
			if (obj[key].is_string())
				return std::stoi(obj[key].get<std::string>());
		} catch(...) {}
	}
	return defVal;
}

void Game::PopulateAdventureModeWindow() {
	// Full dedicated native adventure interface canvas (uses unified bg_interfaces.png)
	wAdventureMode = env->addStaticText(L"", irr::core::recti(0, 0, window_size.Width, window_size.Height), false, false, 0, -1, false);
	wAdventureMode->setDrawBackground(false);
	wAdventureMode->setVisible(false);

	imgAdventureBg = env->addImage(irr::core::recti(0, 0, window_size.Width, window_size.Height), wAdventureMode);
	imgAdventureBg->setVisible(false);

	// 6 Dark Translucent Glass Panels matching Ranking / Ecosystem cards
	const irr::video::SColor cCardBg(220, 9, 15, 32);
	pnlAdventureLeft = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	pnlAdventureLeft->setBackgroundColor(cCardBg);

	stAdventureTitle = env->addStaticText(L"MODO AVENTURA ANI DIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	stAdventureTitle->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	stAdventureTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont)
		stAdventureTitle->setOverrideFont(loginTitleFont);

	pnlAdventureCenter = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	pnlAdventureCenter->setBackgroundColor(cCardBg);

	pnlAdventureDetails = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	pnlAdventureDetails->setBackgroundColor(cCardBg);

	pnlAdventureDetailsRight = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	pnlAdventureDetailsRight->setBackgroundColor(cCardBg);

	pnlAdventureRight = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	pnlAdventureRight->setBackgroundColor(cCardBg);

	pnlAdventureStats = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	pnlAdventureStats->setBackgroundColor(cCardBg);

	auto applyAdvBtnStyle = [&](irr::gui::IGUIButton* b, const wchar_t* label) {
		if(!b) return;
		if(label) b->setText(label);
		if(tFlatBtnDark) {
			b->setImage(tFlatBtnDark);
			b->setPressedImage(tFlatBtnDark);
			b->setScaleImage(true);
			b->setUseAlphaChannel(true);
		}
		b->setDrawBorder(false);
		if(loginCardDescFont) b->setOverrideFont(loginCardDescFont);
		else if(loginUiFont) b->setOverrideFont(loginUiFont);
	};

	// ==================== PANEL IZQUIERDO ====================
	txtAdventureSerie = env->addStaticText(L"1. SELECCIONA LA SERIE:", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	txtAdventureSerie->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) txtAdventureSerie->setOverrideFont(loginCardDescFont);

	cbAdventureSeries = AddComboBox(env, irr::core::recti(0, 0, 10, 10), wAdventureMode, COMBOBOX_ADVENTURE_SERIES);
	cbAdventureSeries->setMaxSelectionRows(8);

	imgAdventureSeriesLogo = env->addImage(irr::core::recti(0, 0, 10, 10), wAdventureMode);
	imgAdventureSeriesLogo->setScaleImage(true);
	imgAdventureSeriesLogo->setUseAlphaChannel(true);
	imgAdventureSeriesLogo->setVisible(false);

	txtAdventureArco = env->addStaticText(L"2. ARCO HIST\u00D3RICO:", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	txtAdventureArco->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) txtAdventureArco->setOverrideFont(loginCardDescFont);

	cbAdventureArc = AddComboBox(env, irr::core::recti(0, 0, 10, 10), wAdventureMode, COMBOBOX_ADVENTURE_ARC);
	cbAdventureArc->setMaxSelectionRows(10);

	stAdventureArcDesc = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventureArcDesc->setWordWrap(true);
	stAdventureArcDesc->setOverrideColor(irr::video::SColor(255, 175, 220, 250));
	stAdventureArcDesc->setVisible(false);

	txtAdventureDeck = env->addStaticText(L"3. TU BARAJA (DECK):", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	txtAdventureDeck->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) txtAdventureDeck->setOverrideFont(loginCardDescFont);

	cbAdventureUserDeck = AddComboBox(env, irr::core::recti(0, 0, 10, 10), wAdventureMode, COMBOBOX_ADVENTURE_USER_DECK);
	cbAdventureUserDeck->setMaxSelectionRows(10);

	btnAdventureDuel = env->addButton(irr::core::recti(0, 0, 10, 10), wAdventureMode, BUTTON_ADVENTURE_DUEL, L"Iniciar Duelo");
	applyAdvBtnStyle(btnAdventureDuel, L"Iniciar Duelo");
	btnAdventureDuel->setOverrideColor(irr::video::SColor(255, 52, 211, 153));

	btnAdventureBack = env->addButton(irr::core::recti(0, 0, 10, 10), wAdventureMode, BUTTON_ADVENTURE_BACK, L"Volver al Lobby");
	applyAdvBtnStyle(btnAdventureBack, L"Volver al Lobby");

	// ==================== PANEL CENTRAL: CATALOGO 4x5 ====================
	txtAdventureCat = env->addStaticText(L"CAT\u00C1LOGO DE DUELISTAS DEL ARCO", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	txtAdventureCat->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
	if(loginCardDescFont) txtAdventureCat->setOverrideFont(loginCardDescFont);

	for(int i = 0; i < 20; ++i) {
		btnAdventureNpcs[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wAdventureMode, BUTTON_ADVENTURE_NPC_0 + i, L"");
		btnAdventureNpcs[i]->setIsPushButton(true);
		applyAdvBtnStyle(btnAdventureNpcs[i], nullptr);
		btnAdventureNpcs[i]->setVisible(false);
	}

	lstAdventureNPC = env->addListBox(irr::core::recti(0, 0, 10, 10), wAdventureMode, LISTBOX_ADVENTURE_NPC, true);
	lstAdventureNPC->setItemHeight(Scale(28));
	lstAdventureNPC->setVisible(false);

	// Fallback combo for backwards compatibility
	cbAdventureNPC = AddComboBox(env, irr::core::recti(0, 0, 10, 10), wAdventureMode, COMBOBOX_ADVENTURE_NPC);
	cbAdventureNPC->setVisible(false);

	// ==================== PANEL DERECHO: GRAN PROTAGONISMO ====================
	imgAdventureNPC = env->addImage(irr::core::recti(0, 0, 10, 10), wAdventureMode);
	imgAdventureNPC->setScaleImage(true);
	imgAdventureNPC->setUseAlphaChannel(true);

	imgAdventureMedal = env->addImage(irr::core::recti(0, 0, 10, 10), wAdventureMode);
	imgAdventureMedal->setScaleImage(true);
	imgAdventureMedal->setUseAlphaChannel(true);
	imgAdventureMedal->setVisible(false);

	stAdventureNPCName = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventureNPCName->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginCardDescFont) stAdventureNPCName->setOverrideFont(loginCardDescFont);

	txtAdventureDiff = env->addStaticText(L"DIFICULTAD NPC:", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	txtAdventureDiff->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardDescFont) txtAdventureDiff->setOverrideFont(loginCardDescFont);

	cbAdventureDifficulty = AddComboBox(env, irr::core::recti(0, 0, 10, 10), wAdventureMode, COMBOBOX_ADVENTURE_DIFFICULTY);
	cbAdventureDifficulty->addItem(L"Normal", 0);
	cbAdventureDifficulty->addItem(L"Leyenda", 1);
	cbAdventureDifficulty->setSelected(0);

	txtAdventureLore = env->addStaticText(L"HISTORIA Y LEYENDA DEL DUELISTA:", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode);
	txtAdventureLore->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) txtAdventureLore->setOverrideFont(loginCardDescFont);

	stAdventureNPCDesc = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventureNPCDesc->setWordWrap(true);
	stAdventureNPCDesc->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stAdventureNPCDesc->setOverrideFont(loginCardDescFont);

	stAdventureDeckDesc = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventureDeckDesc->setWordWrap(true);
	stAdventureDeckDesc->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
	if(loginCardDescFont) stAdventureDeckDesc->setOverrideFont(loginCardDescFont);

	stAdventureDiffDesc = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventureDiffDesc->setWordWrap(true);
	stAdventureDiffDesc->setOverrideColor(irr::video::SColor(255, 190, 205, 225));
	if(loginCardDescFont) stAdventureDiffDesc->setOverrideFont(loginCardDescFont);

	stAdventurePrize = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventurePrize->setWordWrap(true);
	stAdventurePrize->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardDescFont) stAdventurePrize->setOverrideFont(loginCardDescFont);

	stAdventurePrizeStatus = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventurePrizeStatus->setWordWrap(true);
	stAdventurePrizeStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardDescFont) stAdventurePrizeStatus->setOverrideFont(loginCardDescFont);

	wAdventureStatsBox = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, -1, true);
	wAdventureStatsBox->setBackgroundColor(cCardBg);

	stAdventureStatsText = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAdventureMode);
	stAdventureStatsText->setWordWrap(true);
	stAdventureStatsText->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stAdventureStatsText->setOverrideFont(loginCardDescFont);

	stAdventureNPCLevel = stAdventureNPCName;
	stAdventureNPCDeck = stAdventureDeckDesc;

	ResizeAdventureMode();
}

void Game::UpdateAdventureNPCImagePosition(int boxX, int boxY, int boxW, int boxH) {
	if(!imgAdventureNPC)
		return;

	irr::core::recti targetRect(boxX, boxY, boxX + boxW, boxY + boxH);

	int selected = -1;
	if(lstAdventureNPC)
		selected = lstAdventureNPC->getSelected();
	if(selected < 0 && cbAdventureNPC)
		selected = cbAdventureNPC->getSelected();

	if(selected >= 0 && selected < (int)adventureNpcList.size()) {
		const auto& npc = adventureNpcList[selected];
		auto utf8Avatar = Utils::ToUTF8IfNeeded(npc.avatarFile);

		bool prevMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, true);
		driver->setTextureCreationFlag(irr::video::ETCF_OPTIMIZED_FOR_QUALITY, true);
		auto tex = LoadCharacterTexture(utf8Avatar);
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, prevMip);

		if(tex) {
			const auto orig = tex->getOriginalSize();
			if(orig.Width > 0 && orig.Height > 0 && boxW > 0 && boxH > 0) {
				float imgAspect = (float)orig.Width / (float)orig.Height;
				float boxAspect = (float)boxW / (float)boxH;
				int drawW, drawH;
				if(imgAspect > boxAspect) {
					drawW = boxW;
					drawH = (int)(boxW / imgAspect);
				} else {
					drawH = boxH;
					drawW = (int)(boxH * imgAspect);
				}
				int drawX = boxX + (boxW - drawW) / 2;
				int drawY = boxY + (boxH - drawH) / 2;
				targetRect = irr::core::recti(drawX, drawY, drawX + drawW, drawY + drawH);

				// Direct high-definition texture rendering using hardware GPU bilinear/anisotropic filtering
				imgAdventureNPC->setImage(tex);
			}
		}
	}
	imgAdventureNPC->setRelativePosition(targetRect);
}

void Game::ApplyAdventureSelectFont(irr::gui::IGUIComboBox* cb) {
	auto* f = loginCardDescFont ? loginCardDescFont : adventureSelectFont;
	if(!cb || !f) return;
	for(auto child : cb->getChildren()) {
		if(child->getType() == irr::gui::EGUIET_STATIC_TEXT) {
			((irr::gui::IGUIStaticText*)child)->setOverrideFont(f);
		}
	}
}

void Game::ApplyRoomSelectFont(irr::gui::IGUIComboBox* cb) {
	if(!cb || !roomSelectFont) return;
	for(auto child : cb->getChildren()) {
		if(child->getType() == irr::gui::EGUIET_STATIC_TEXT) {
			((irr::gui::IGUIStaticText*)child)->setOverrideFont(roomSelectFont);
		}
	}
}

void Game::ApplyDuelBtnStyle(irr::gui::IGUIButton* b) {
	if(!b) return;
	if(tFlatBtnDark) {
		b->setImage(tFlatBtnDark);
		b->setPressedImage(tFlatBtnDark);
		b->setScaleImage(true);
		b->setUseAlphaChannel(true);
	}
	b->setDrawBorder(false);
}

void Game::ResizeAdventureMode() {
	if(!wAdventureMode)
		return;

	const int W = window_size.Width;
	const int H = window_size.Height;
	wAdventureMode->setRelativePosition(irr::core::recti(0, 0, W, H));
	if(imgAdventureBg)
		imgAdventureBg->setRelativePosition(irr::core::recti(0, 0, W, H));

	// Top Nav Bar + unified header space allocation (matching Ranking / Ecosystem screens)
	const int navH = Scale(48);
	const int padX = std::max(Scale(16), (int)(W * 0.022f));
	const int topY = navH + Scale(14);
	const int pnlTop = topY + Scale(58);
	const int pnlBottom = H - Scale(12);
	const int gap = Scale(12);
	const int innerPad = Scale(10);

	if(stAdventureTitle)
		stAdventureTitle->setRelativePosition(irr::core::recti(padX, topY, padX + Scale(480), topY + Scale(38)));
	if(btnAdventureBack)
		btnAdventureBack->setRelativePosition(irr::core::recti(W - padX - Scale(165), topY + Scale(2), W - padX, topY + Scale(36)));

	const int usableW = W - 2 * padX - gap;
	const int actionBtnH = Scale(36);
	const int statsH = Scale(54);
	const int gapBetweenStatsAndBtns = Scale(8);
	const int bloque5H = innerPad + statsH + gapBetweenStatsAndBtns + actionBtnH + innerPad;
	const int bloque5Top = pnlBottom - bloque5H;
	const int bloque4Bottom = bloque5Top - gap;
	const int bloque4H = std::max(Scale(130), bloque4Bottom - pnlTop);
	const int avatarStageH = std::max(Scale(110), bloque4H - 2 * innerPad);

	// Bloque 4 sizing: character portrait ratio (approx. 0.75)
	const int targetRightW = (int)(avatarStageH * 0.75f) + 2 * innerPad;
	const int colRightW = std::max(Scale(250), std::min((int)(usableW * 0.32f), targetRightW));
	const int leftAreaW = usableW - colRightW;

	const int xLeft = padX;
	const int xRight = xLeft + leftAreaW + gap;

	// ==================== BLOQUE 1: SELECTORES EN UNA FILA ====================
	const int labelH = Scale(20);
	const int gapLabelCombo = Scale(4);
	const int comboH = Scale(26);
	const int topBarH = innerPad + labelH + gapLabelCombo + comboH + innerPad;
	if(pnlAdventureLeft)
		pnlAdventureLeft->setRelativePosition(irr::core::recti(xLeft, pnlTop, xLeft + leftAreaW, pnlTop + topBarH));

	if(imgAdventureSeriesLogo)
		imgAdventureSeriesLogo->setVisible(false);
	if(stAdventureArcDesc)
		stAdventureArcDesc->setVisible(false);
	if(lstAdventureNPC)
		lstAdventureNPC->setVisible(false);

	const int selGap = Scale(8);
	const int selW = (leftAreaW - 2 * innerPad - 2 * selGap) / 3;
	const int selY = pnlTop + innerPad;

	if(txtAdventureSerie)
		txtAdventureSerie->setRelativePosition(irr::core::recti(xLeft + innerPad, selY, xLeft + innerPad + selW, selY + labelH));
	if(cbAdventureSeries)
		cbAdventureSeries->setRelativePosition(irr::core::recti(xLeft + innerPad, selY + labelH + gapLabelCombo, xLeft + innerPad + selW, selY + labelH + gapLabelCombo + comboH));

	const int xCol2 = xLeft + innerPad + selW + selGap;
	if(txtAdventureArco)
		txtAdventureArco->setRelativePosition(irr::core::recti(xCol2, selY, xCol2 + selW, selY + labelH));
	if(cbAdventureArc)
		cbAdventureArc->setRelativePosition(irr::core::recti(xCol2, selY + labelH + gapLabelCombo, xCol2 + selW, selY + labelH + gapLabelCombo + comboH));

	const int xCol3 = xCol2 + selW + selGap;
	if(txtAdventureDeck)
		txtAdventureDeck->setRelativePosition(irr::core::recti(xCol3, selY, xLeft + leftAreaW - innerPad, selY + labelH));
	if(cbAdventureUserDeck)
		cbAdventureUserDeck->setRelativePosition(irr::core::recti(xCol3, selY + labelH + gapLabelCombo, xLeft + leftAreaW - innerPad, selY + labelH + gapLabelCombo + comboH));

	// ==================== BLOQUE 2: CATALOGO 4x5 ====================
	const int catTop = pnlTop + topBarH + gap;
	const int cols = 4;
	const int rows = 5;
	const int cellGapX = Scale(10);
	const int cellGapY = Scale(8);
	const int btnCellH = Scale(32);
	const int gridHeaderH = Scale(24);
	const int gridHeaderGap = Scale(10);
	const int catH = innerPad + gridHeaderH + gridHeaderGap + rows * btnCellH + (rows - 1) * cellGapY + innerPad;
	const int catBottom = catTop + catH;

	if(pnlAdventureCenter)
		pnlAdventureCenter->setRelativePosition(irr::core::recti(xLeft, catTop, xLeft + leftAreaW, catBottom));

	const int cx = xLeft + innerPad;
	const int cw = leftAreaW - 2 * innerPad;
	if(txtAdventureCat)
		txtAdventureCat->setRelativePosition(irr::core::recti(cx, catTop + innerPad, cx + cw, catTop + innerPad + gridHeaderH));

	const int gridTop = catTop + innerPad + gridHeaderH + gridHeaderGap;
	const int btnCellW = std::max(Scale(50), (cw - (cols - 1) * cellGapX) / cols);

	for(int i = 0; i < 20; ++i) {
		if(!btnAdventureNpcs[i]) continue;
		int r = i / cols;
		int c = i % cols;
		int bx = cx + c * (btnCellW + cellGapX);
		int by = gridTop + r * (btnCellH + cellGapY);
		btnAdventureNpcs[i]->setRelativePosition(irr::core::recti(bx, by, bx + btnCellW, by + btnCellH));
	}

	// ==================== BLOQUES 3.1 y 3.2: REDUCED HEIGHT FOR MORE BREATHING ROOM ====================
	const int detailsTop = catBottom + gap;
	const int detailsBottom = pnlBottom;
	const int subGap = gap;
	const int subLeftW = (leftAreaW - subGap) / 2;
	const int subRightW = (leftAreaW - subGap) - subLeftW;
	const int subRightPanelX = xLeft + subLeftW + subGap;

	if(pnlAdventureDetails)
		pnlAdventureDetails->setRelativePosition(irr::core::recti(xLeft, detailsTop, xLeft + subLeftW, detailsBottom));
	if(pnlAdventureDetailsRight)
		pnlAdventureDetailsRight->setRelativePosition(irr::core::recti(subRightPanelX, detailsTop, xLeft + leftAreaW, detailsBottom));

	const int dy = detailsTop + innerPad;
	const int dh = std::max(Scale(60), detailsBottom - innerPad - dy);

	// Bloque 3.1 (Izquierda): Nombre + Nivel + Historia + Deck
	const int dx = xLeft + innerPad;
	const int dw = subLeftW - 2 * innerPad;
	if(stAdventureNPCName)
		stAdventureNPCName->setRelativePosition(irr::core::recti(dx, dy, dx + dw, dy + Scale(20)));
	if(txtAdventureLore)
		txtAdventureLore->setRelativePosition(irr::core::recti(dx, dy + Scale(24), dx + dw, dy + Scale(44)));
	const int loreTop = dy + Scale(54); // Aire generoso entre título de historia y descripción
	const int loreAvail = std::max(Scale(30), dh - Scale(62));
	const int loreH = std::max(Scale(20), (int)(loreAvail * 0.40f));
	if(stAdventureNPCDesc)
		stAdventureNPCDesc->setRelativePosition(irr::core::recti(dx, loreTop, dx + dw, loreTop + loreH));
	if(stAdventureDeckDesc) {
		stAdventureDeckDesc->setVisible(true);
		stAdventureDeckDesc->setRelativePosition(irr::core::recti(dx, loreTop + loreH + Scale(10), dx + dw, detailsBottom - innerPad));
	}

	// Bloque 3.2 (Derecha): Dificultad + Premios + Medalla
	const int rx32 = subRightPanelX + innerPad;
	const int rw32 = subRightW - 2 * innerPad;
	const int diffLabelW = Scale(185);
	const int diffComboW = Scale(120);
	if(txtAdventureDiff)
		txtAdventureDiff->setRelativePosition(irr::core::recti(rx32, dy + Scale(2), rx32 + diffLabelW, dy + Scale(24)));
	if(cbAdventureDifficulty)
		cbAdventureDifficulty->setRelativePosition(irr::core::recti(rx32 + diffLabelW + Scale(6), dy, rx32 + diffLabelW + Scale(6) + diffComboW, dy + Scale(26)));
	if(stAdventureDiffDesc)
		stAdventureDiffDesc->setRelativePosition(irr::core::recti(rx32, dy + Scale(32), rx32 + rw32, dy + Scale(54)));

	const int prizeTop = dy + Scale(58);
	const int prizeAvailH = std::max(Scale(36), detailsBottom - innerPad - prizeTop);
	const int mSize = std::min(prizeAvailH, Scale(60));
	const bool showMedal = (imgAdventureMedal && imgAdventureMedal->isVisible());
	const int prizeTextW = showMedal ? (rw32 - mSize - Scale(8)) : rw32;

	if(imgAdventureMedal)
		imgAdventureMedal->setRelativePosition(irr::core::recti(rx32 + rw32 - mSize, prizeTop, rx32 + rw32, prizeTop + mSize));
	if(stAdventurePrize)
		stAdventurePrize->setRelativePosition(irr::core::recti(rx32, prizeTop, rx32 + prizeTextW, prizeTop + std::max(Scale(26), prizeAvailH - Scale(52))));
	if(stAdventurePrizeStatus)
		stAdventurePrizeStatus->setRelativePosition(irr::core::recti(rx32, prizeTop + std::max(Scale(28), prizeAvailH - Scale(20)), rx32 + rw32, prizeTop + prizeAvailH));
	if (auto* pTxt = wAdventureMode ? (irr::gui::IGUIStaticText*)wAdventureMode->getElementFromId(99101, true) : nullptr) {
		if (auto* pBg = (irr::gui::IGUIStaticText*)wAdventureMode->getElementFromId(99102, true)) {
			if (auto* pFill = (irr::gui::IGUIStaticText*)wAdventureMode->getElementFromId(99103, true)) {
				int bx = rx32;
				int bw = std::max(100, rw32);
				int by = prizeTop + std::max(Scale(28), prizeAvailH - Scale(20)) - Scale(28);
				pTxt->setRelativePosition(irr::core::recti(bx, by, bx + bw, by + Scale(16)));
				pBg->setRelativePosition(irr::core::recti(bx, by + Scale(18), bx + bw, by + Scale(25)));
				int curW = std::max(2, pFill->getRelativePosition().getWidth());
				pFill->setRelativePosition(irr::core::recti(bx, by + Scale(18), bx + std::min(bw, curW), by + Scale(25)));
			}
		}
	}

	// ==================== BLOQUE 4: IMAGEN DEL PERSONAJE ====================
	if(pnlAdventureRight)
		pnlAdventureRight->setRelativePosition(irr::core::recti(xRight, pnlTop, xRight + colRightW, bloque4Bottom));

	const int rx = xRight + innerPad;
	const int rw = colRightW - 2 * innerPad;
	UpdateAdventureNPCImagePosition(rx, pnlTop + innerPad, rw, avatarStageH);

	// ==================== BLOQUE 5: WIN RATE + BOTONES INICIAR DUELO / VOLVER ====================
	if(pnlAdventureStats)
		pnlAdventureStats->setRelativePosition(irr::core::recti(xRight, bloque5Top, xRight + colRightW, pnlBottom));

	const int statsY = bloque5Top + innerPad;
	if(wAdventureStatsBox)
		wAdventureStatsBox->setRelativePosition(irr::core::recti(rx, statsY, rx + rw, statsY + statsH));
	if(stAdventureStatsText)
		stAdventureStatsText->setRelativePosition(irr::core::recti(rx + Scale(8), statsY + Scale(6), rx + rw - Scale(8), statsY + statsH - Scale(6)));

	const int actionBtnY = statsY + statsH + gapBetweenStatsAndBtns;
	if(btnAdventureDuel)
		btnAdventureDuel->setRelativePosition(irr::core::recti(rx, actionBtnY, rx + rw, actionBtnY + actionBtnH));

	ApplyAdventureSelectFont(cbAdventureSeries);
	ApplyAdventureSelectFont(cbAdventureArc);
	ApplyAdventureSelectFont(cbAdventureUserDeck);
	ApplyAdventureSelectFont(cbAdventureDifficulty);

	if(wTopNavBar && wTopNavBar->isVisible()) {
		env->getRootGUIElement()->bringToFront(wTopNavBar);
	}
}

static int s_advRestoreArcId = -1;
static int s_advRestoreNpcId = -1;

void Game::OnAdventureSeriesChanged() {
	int sel = cbAdventureSeries->getSelected();
	if (sel < 0 || sel >= (int)adventureSeriesList.size())
		return;

	const auto& series = adventureSeriesList[sel];

	if(imgAdventureSeriesLogo)
		imgAdventureSeriesLogo->setVisible(false);
	ResizeAdventureMode();

	if (stAdventureTitle) {
		stAdventureTitle->setText(L"MODO AVENTURA ANI DIMENSION");
	}
	{
		static irr::gui::IGUIStaticText* s_stAdvProgTxt = nullptr;
		static irr::gui::IGUIStaticText* s_stAdvProgBg = nullptr;
		static irr::gui::IGUIStaticText* s_stAdvProgFill = nullptr;
		auto env = device->getGUIEnvironment();
		if (!s_stAdvProgTxt && env && wAdventureMode) {
			s_stAdvProgTxt = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, 99101);
			s_stAdvProgTxt->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
			if (loginCardDescFont) s_stAdvProgTxt->setOverrideFont(loginCardDescFont);
			s_stAdvProgBg = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, 99102);
			s_stAdvProgBg->setDrawBackground(true);
			s_stAdvProgBg->setBackgroundColor(irr::video::SColor(255, 15, 23, 42));
			s_stAdvProgFill = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAdventureMode, 99103);
			s_stAdvProgFill->setDrawBackground(true);
			s_stAdvProgFill->setBackgroundColor(irr::video::SColor(255, 56, 189, 248));
		}
		int lvS = 1;
		double pct = 0.0;
		try {
			auto spJson = FetchAdventureApi(epro::format("/api/adventure/series-progress?token={}", sessionToken));
			if (spJson.contains("series") && spJson["series"].is_array()) {
				for (const auto& sp : spJson["series"]) {
					if (sp.value("serieId", 0) == series.id) {
						lvS = sp.value("nivelSerie", 1);
						long long expS = sp.value("expSerie", 1LL);
						long long expMin = sp.value("expMin", 0LL);
						long long expNext = sp.value("expNext", 100LL);
						if (lvS >= 150) pct = 100.0;
						else if (expNext > expMin) pct = std::clamp(((double)(expS - expMin) * 100.0) / (double)(expNext - expMin), 0.0, 100.0);
						break;
					}
				}
			}
		} catch (...) {}
		if (s_stAdvProgTxt && s_stAdvProgBg && s_stAdvProgFill && stAdventurePrizeStatus) {
			auto rStat = stAdventurePrizeStatus->getRelativePosition();
			int bx = rStat.UpperLeftCorner.X;
			int bw = std::max(100, rStat.getWidth());
			int by = rStat.UpperLeftCorner.Y - Scale(28);
			s_stAdvProgTxt->setText(epro::format(L"Nivel de Serie: Nv. {} / 150 ({:.1f}%)", lvS, pct).c_str());
			s_stAdvProgTxt->setRelativePosition(irr::core::recti(bx, by, bx + bw, by + Scale(16)));
			s_stAdvProgBg->setRelativePosition(irr::core::recti(bx, by + Scale(18), bx + bw, by + Scale(25)));
			int fillW = std::max(2, (int)(bw * (pct / 100.0)));
			s_stAdvProgFill->setRelativePosition(irr::core::recti(bx, by + Scale(18), bx + fillW, by + Scale(25)));
		}
	}

	// Fetch Arcos for selected Series
	adventureArcList.clear();
	cbAdventureArc->clear();

	try {
		std::string endpoint = epro::format("/api/series/{}/arcos", series.id);
		auto json = FetchAdventureApi(endpoint);
		if (json.contains("arcos") && json["arcos"].is_array()) {
			for (const auto& item : json["arcos"]) {
				AdventureArcInfo arc;
				arc.id = SafeJsonInt(item, "Id", SafeJsonInt(item, "id", 0));
				arc.serieId = SafeJsonInt(item, "SerieId", SafeJsonInt(item, "serieId", series.id));
				arc.name = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "Name", SafeJsonStr(item, "name", "")));
				arc.description = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "Description", SafeJsonStr(item, "description", "")));
				adventureArcList.push_back(std::move(arc));
			}
		}
	} catch(...) {}

	// Fallback Arcos for Duel Monsters if offline
	if (adventureArcList.empty() && series.id == 1) {
		static const struct { int id; const wchar_t* name; const wchar_t* desc; } fbArcos[] = {
			{1, L"Ciudad Domino", L"El inicio del viaje del faraón y sus amigos en las calles de Ciudad Domino."},
			{2, L"Reino de los Duelistas", L"El torneo en la isla privada de Maximillion Pegasus con las almas en juego."},
			{3, L"Ciudad Batallas", L"El legendario torneo organizado por Seto Kaiba con las Cartas de los Dioses Egipcios."},
			{4, L"Mundo Virtual de Noah", L"El rapto digital perpetrado por Noah Kaiba y los Cinco Grandes de KaibaCorp."},
			{5, L"El Sello de Oricalcos", L"La amenaza milenaria de Dartz y la oscuridad ancestral del Oricalcos."},
			{6, L"Egipto y Memorias del Faraon", L"El duelo supremo a través de las arenas del tiempo por la memoria eterna de Atem."}
		};
		for (const auto& fb : fbArcos) {
			AdventureArcInfo arc;
			arc.id = fb.id;
			arc.serieId = 1;
			arc.name = fb.name;
			arc.description = fb.desc;
			adventureArcList.push_back(std::move(arc));
		}
	}

	for (size_t i = 0; i < adventureArcList.size(); ++i) {
		cbAdventureArc->addItem(adventureArcList[i].name.c_str(), (int)i);
	}
	if (cbAdventureArc->getItemCount() > 0) {
		int arcSel = 0;
		if (s_advRestoreArcId >= 0) {
			for (size_t i = 0; i < adventureArcList.size(); ++i) {
				if (adventureArcList[i].id == s_advRestoreArcId) {
					arcSel = (int)i;
					break;
				}
			}
			s_advRestoreArcId = -1;
		}
		cbAdventureArc->setSelected(arcSel);
	}

	ApplyAdventureSelectFont(cbAdventureSeries);
	ApplyAdventureSelectFont(cbAdventureArc);
	ApplyAdventureSelectFont(cbAdventureUserDeck);
	ApplyAdventureSelectFont(cbAdventureDifficulty);

	OnAdventureArcChanged();
}

void Game::OnAdventureArcChanged() {
	int sel = cbAdventureArc->getSelected();
	if (sel < 0 || sel >= (int)adventureArcList.size()) {
		stAdventureArcDesc->setText(L"");
		adventureNpcList.clear();
		lstAdventureNPC->clear();
		cbAdventureNPC->clear();
		UpdateAdventureNPCDisplay();
		return;
	}

	const auto& arc = adventureArcList[sel];
	stAdventureArcDesc->setText(arc.description.c_str());

	// Fetch NPCs for selected Arc
	adventureNpcList.clear();
	lstAdventureNPC->clear();
	cbAdventureNPC->clear();

	try {
		std::string endpoint = epro::format("/api/arcos/{}/npcs", arc.id);
		auto json = FetchAdventureApi(endpoint, isLoggedIn ? sessionToken : "");
		isPlayerAdmin = json.contains("isAdmin") && json["isAdmin"].is_boolean() ? json["isAdmin"].get<bool>() : false;
		if (json.contains("npcs") && json["npcs"].is_array()) {
			for (const auto& item : json["npcs"]) {
				AdventureNpcInfo npc;
				npc.id = SafeJsonInt(item, "Id", SafeJsonInt(item, "id", 0));
				npc.level = SafeJsonInt(item, "Level", SafeJsonInt(item, "level", 1));
				npc.name = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "Name", SafeJsonStr(item, "name", "")));
				npc.avatarFile = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "AvatarFile", SafeJsonStr(item, "avatarFile", "")));
				npc.deckFile = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "DeckFile", SafeJsonStr(item, "deckFile", "Skull servant 2026.ydk")));
				npc.deckFileHard = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "DeckFileHard", SafeJsonStr(item, "deckFileHard", "")));
				npc.serverImagePath = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "ServerImagePath", SafeJsonStr(item, "serverImagePath", "")));
				npc.difficulty = SafeJsonInt(item, "Difficulty", SafeJsonInt(item, "difficulty", 1));
				npc.description = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "Description", SafeJsonStr(item, "description", "")));
				npc.deckDescription = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "DeckDescription", SafeJsonStr(item, "deckDescription", "")));
				npc.premioNormalStarShips = SafeJsonInt(item, "PremioNormalStarShips", 0);
				npc.activoNormal = item.contains("ActivoNormal") && item["ActivoNormal"].is_boolean() ? item["ActivoNormal"].get<bool>() : (npc.premioNormalStarShips > 0);
				npc.premioLeyenda = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "PremioLeyenda", ""));
				npc.activoLeyenda = item.contains("ActivoLeyenda") && item["ActivoLeyenda"].is_boolean() ? item["ActivoLeyenda"].get<bool>() : false;
				npc.duelosNormal = SafeJsonInt(item, "DuelosNormal", 0);
				npc.premioNormalEntregado = item.contains("PremioNormalEntregado") && item["PremioNormalEntregado"].is_boolean() ? item["PremioNormalEntregado"].get<bool>() : false;
				npc.medallaDesbloqueada = item.contains("MedallaDesbloqueada") && item["MedallaDesbloqueada"].is_boolean() ? item["MedallaDesbloqueada"].get<bool>() : false;
				npc.userWins = SafeJsonInt(item, "UserWins", 0);
				npc.userLosses = SafeJsonInt(item, "UserLosses", 0);
				npc.globalWins = SafeJsonInt(item, "GlobalWins", 0);
				npc.globalLosses = SafeJsonInt(item, "GlobalLosses", 0);
				adventureNpcList.push_back(std::move(npc));
			}
		}
	} catch(...) {}

	// Fallback NPCs if offline
	if (adventureNpcList.empty() && arc.id == 1) {
		static const struct { int lv; const wchar_t* name; const wchar_t* av; const wchar_t* dk; const wchar_t* desc; const wchar_t* ddesc; } fb[] = {
			{1, L"Tea Gardner", L"tea_domino.png", L"Npc_Nv1_Tea.ydk", L"La leal amiga de Yugi que siempre cree en el Corazón de las Cartas.", L"Estrategia de monstruos lanzadores de conjuros y hadas con soporte defensivo."},
			{3, L"Tristan Taylor", L"tristan_domino.png", L"Npc_Nv3_Tristan.ydk", L"El protector incondicional de sus amigos con coraje indomable.", L"Baraja de monstruos tipo Guerrero y Máquina con ataques directos."},
			{5, L"Joey Wheeler", L"joey_domino.png", L"Npc_Nv5_Joey.ydk", L"Un duelista impulsivo cuyo espíritu competitivo supera cualquier reto.", L"Estrategia guerrera agresiva basada en apuestas de suerte y fusiones clásicas."},
			{6, L"Solomon Muto", L"solomon_domino.png", L"Npc_Nv6_Solomon.ydk", L"El sabio abuelo de Yugi y dueño de la tienda de juegos Kame.", L"Baraja milenaria con invocaciones pesadas y control defensivo."},
			{8, L"Yugi Muto", L"yugi_domino.png", L"Npc_Nv8_Yugi.ydk", L"El estudiante que despertó el alma del antiguo faraón.", L"Arquetipo de Mago Oscuro con soporte de cartas mágicas de remoción."},
			{10, L"Seto Kaiba", L"kaiba_domino.png", L"Npc_Nv10_Kaiba.ydk", L"Presidente de KaibaCorp obsesionado con la victoria suprema.", L"Fuerza destructiva imparable con el Dragón Blanco de Ojos Azules."}
		};
		for (const auto& item : fb) {
			AdventureNpcInfo npc;
			npc.id = item.lv;
			npc.level = item.lv;
			npc.name = item.name;
			npc.avatarFile = item.av;
			npc.deckFile = item.dk;
			npc.description = item.desc;
			npc.deckDescription = item.ddesc;
			adventureNpcList.push_back(std::move(npc));
		}
	}

	for (int i = 0; i < 20; ++i) {
		if (btnAdventureNpcs[i])
			btnAdventureNpcs[i]->setVisible(false);
	}

	for (size_t i = 0; i < adventureNpcList.size(); ++i) {
		const auto& npc = adventureNpcList[i];
		std::wstring entry = epro::format(L"Lv.{:02d} - {}", npc.level, npc.name);
		lstAdventureNPC->addItem(entry.c_str());
		cbAdventureNPC->addItem(entry.c_str(), (int)i);
		if (i < 20 && btnAdventureNpcs[i]) {
			bool unlockedByLevel = isPlayerAdmin || !isLoggedIn || (playerLevel >= npc.level);
			btnAdventureNpcs[i]->setText(entry.c_str());
			btnAdventureNpcs[i]->setVisible(true);
			btnAdventureNpcs[i]->setEnabled(unlockedByLevel);
			btnAdventureNpcs[i]->setPressed(i == 0);
		}
	}

	if (lstAdventureNPC->getItemCount() > 0) {
		int npcSel = 0;
		if (s_advRestoreNpcId >= 0) {
			for (size_t i = 0; i < adventureNpcList.size(); ++i) {
				if (adventureNpcList[i].id == s_advRestoreNpcId) {
					npcSel = (int)i;
					break;
				}
			}
			s_advRestoreNpcId = -1;
		}
		lstAdventureNPC->setSelected(npcSel);
		cbAdventureNPC->setSelected(npcSel);
		for (int i = 0; i < 20 && i < (int)adventureNpcList.size(); ++i) {
			if (btnAdventureNpcs[i])
				btnAdventureNpcs[i]->setPressed(i == npcSel);
		}
	}

	UpdateAdventureNPCDisplay();
}

void Game::SelectAdventureNpc(int idx) {
	if (idx < 0 || idx >= (int)adventureNpcList.size())
		return;
	if (lstAdventureNPC)
		lstAdventureNPC->setSelected(idx);
	if (cbAdventureNPC)
		cbAdventureNPC->setSelected(idx);
	UpdateAdventureNPCDisplay();
}

void Game::UpdateAdventureNPCDisplay() {
	int selected = lstAdventureNPC ? lstAdventureNPC->getSelected() : -1;
	if (selected < 0 && cbAdventureNPC)
		selected = cbAdventureNPC->getSelected();

	for (int i = 0; i < 20; ++i) {
		if (btnAdventureNpcs[i])
			btnAdventureNpcs[i]->setPressed(i == selected);
	}

	if (selected < 0 || selected >= (int)adventureNpcList.size()) {
		stAdventureNPCName->setText(L"");
		stAdventureNPCDesc->setText(L"");
		if (stAdventurePrize) stAdventurePrize->setText(L"");
		if (stAdventurePrizeStatus) stAdventurePrizeStatus->setText(L"");
		if (stAdventureStatsText) stAdventureStatsText->setText(L"");
		stAdventureDeckDesc->setText(L"");
		imgAdventureNPC->setVisible(false);
		if (imgAdventureMedal) imgAdventureMedal->setVisible(false);
		btnAdventureDuel->setEnabled(false);
		return;
	}

	const auto& npc = adventureNpcList[selected];
	stAdventureNPCName->setText(epro::format(L"[NIVEL {}] {}", npc.level, npc.name).c_str());

	auto formatStarShips = [](int val) -> std::wstring {
		std::wstring s = std::to_wstring(val);
		int n = static_cast<int>(s.length()) - 3;
		while (n > 0) {
			s.insert(n, L",");
			n -= 3;
		}
		return s;
	};
	std::wstring baseDesc = !npc.description.empty()
		? npc.description
		: L"Duelista preparado para poner a prueba tu temple y estrategia.";
	stAdventureNPCDesc->setText(baseDesc.c_str());

	int diff = cbAdventureDifficulty ? cbAdventureDifficulty->getSelected() : 0;
	if (diff == 0) {
		if (stAdventureDiffDesc)
			stAdventureDiffDesc->setText(L"Modo Normal: Baraja estandar del duelista, ideal para practicar y sumar victorias.");
		if (npc.activoNormal) {
			if (stAdventurePrize) {
				stAdventurePrize->setVisible(true);
				stAdventurePrize->setText(epro::format(L"PREMIO NORMAL: {} StarShips", formatStarShips(npc.premioNormalStarShips)).c_str());
			}
			if (stAdventurePrizeStatus) {
				stAdventurePrizeStatus->setVisible(true);
				stAdventurePrizeStatus->setText(npc.premioNormalEntregado ? L"Estado: Reclamado" : L"Estado: Disponible al ganar");
			}
		} else {
			if (stAdventurePrize)
				stAdventurePrize->setVisible(false);
			if (stAdventurePrizeStatus)
				stAdventurePrizeStatus->setVisible(false);
		}
		if (imgAdventureMedal)
			imgAdventureMedal->setVisible(false);
	} else {
		if (stAdventureDiffDesc)
			stAdventureDiffDesc->setText(epro::format(L"Modo Leyenda: Baraja maestra potenciada. Req: Nivel {}+ y 10 duelos Normal.", npc.level).c_str());
		std::wstring premioLeyendaStr = (npc.activoLeyenda && !npc.premioLeyenda.empty())
			? epro::format(L"PREMIO LEYENDA: +50% EXP y +50% StarShips Base vs Normal.\n{}", npc.premioLeyenda)
			: L"PREMIO LEYENDA: +50% EXP Base y +50% StarShips Base en comparaci\u00F3n al modo Normal.";
		if (stAdventurePrize) {
			stAdventurePrize->setVisible(true);
			stAdventurePrize->setText(premioLeyendaStr.c_str());
		}

		int faltanLeyenda = std::max(0, 10 - npc.duelosNormal);
		if (stAdventurePrizeStatus) {
			stAdventurePrizeStatus->setVisible(true);
			if (npc.medallaDesbloqueada)
				stAdventurePrizeStatus->setText(L"Estado: Medalla Desbloqueada");
			else if (isPlayerAdmin)
				stAdventurePrizeStatus->setText(L"Estado: Acceso Total (Administrador)");
			else if (faltanLeyenda == 0)
				stAdventurePrizeStatus->setText(L"Estado: Lista para reclamar en Leyenda");
			else
				stAdventurePrizeStatus->setText(epro::format(L"Requisito: Nivel {}+ y 10 duelos Normal (llevas {}/10, faltan {})", npc.level, npc.duelosNormal, faltanLeyenda).c_str());
		}
		if (imgAdventureMedal) {
			if (npc.activoLeyenda) {
				auto mTex = LoadMedalTexture(npc.level);
				if (mTex) {
					imgAdventureMedal->setImage(mTex);
					imgAdventureMedal->setVisible(true);
				} else {
					imgAdventureMedal->setVisible(false);
				}
			} else {
				imgAdventureMedal->setVisible(false);
			}
		}
	}

	if (btnAdventureDuel) {
		bool canChallenge = isPlayerAdmin;
		if (!canChallenge) {
			try {
				auto chkResp = FetchAdventureApi(epro::format("/api/adventure/challenge?token={}&npcId={}&modalidad={}", sessionToken, npc.id, (diff == 0) ? "NPC_NORMAL" : "NPC_LEYENDA"));
				canChallenge = chkResp.value("allowed", false);
				if (!canChallenge && stAdventurePrizeStatus && chkResp.contains("error") && chkResp["error"].is_string()) {
					std::string errS = chkResp["error"].get<std::string>();
					if (!errS.empty()) {
						stAdventurePrizeStatus->setVisible(true);
						stAdventurePrizeStatus->setText(BufferIO::DecodeUTF8(errS).c_str());
					}
				}
			} catch (...) { canChallenge = true; }
		}
		btnAdventureDuel->setEnabled(canChallenge);
	}

	if (stAdventureStatsText) {
		int userTotal = npc.userWins + npc.userLosses;
		double userWr = userTotal > 0 ? (npc.userWins * 100.0 / userTotal) : 0.0;
		int globalTotal = npc.globalWins + npc.globalLosses;
		double globalWr = globalTotal > 0 ? (npc.globalWins * 100.0 / globalTotal) : 0.0;
		stAdventureStatsText->setText(epro::format(
			L"Tu Win Rate: {:.1f}% ({}G - {}P)\nWin Rate Global: {:.1f}% ({}G - {}P)",
			userWr, npc.userWins, npc.userLosses,
			globalWr, npc.globalWins, npc.globalLosses
		).c_str());
	}

	if (!npc.deckDescription.empty()) {
		stAdventureDeckDesc->setText(epro::format(L"Estrategia del Deck: {}", npc.deckDescription).c_str());
	} else {
		stAdventureDeckDesc->setText(L"Estrategia del Deck: Invocaciones tacticas y hechizos milenarios.");
	}

	bool unlockedByLevel = isPlayerAdmin || !isLoggedIn || (playerLevel >= npc.level);
	btnAdventureDuel->setEnabled(unlockedByLevel);
	selectedAdventureNPCName = npc.name;
	std::wstring deckToUse = (diff == 1 && !npc.deckFileHard.empty()) ? npc.deckFileHard : npc.deckFile;
	if (deckToUse.empty()) {
		deckToUse = npc.deckFile;
	}
	selectedAdventureBotDeckName = deckToUse;
	if (selectedAdventureBotDeckName.size() > 4 && 
	    selectedAdventureBotDeckName.substr(selectedAdventureBotDeckName.size() - 4) == L".ydk") {
		selectedAdventureBotDeckName = selectedAdventureBotDeckName.substr(0, selectedAdventureBotDeckName.size() - 4);
	}

	auto utf8Avatar = Utils::ToUTF8IfNeeded(npc.avatarFile);
	bool prevMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, true);
	driver->setTextureCreationFlag(irr::video::ETCF_OPTIMIZED_FOR_QUALITY, true);
	auto tex = LoadCharacterTexture(utf8Avatar);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, prevMip);

	if(tex) {
		imgAdventureNPC->setImage(tex);
		imgAdventureNPC->setVisible(true);
	} else {
		imgAdventureNPC->setVisible(false);
	}

	ResizeAdventureMode();
}

void Game::RefreshAdventureMode() {
	int prevSeriesId = -1;
	if (cbAdventureSeries) {
		int sIdx = cbAdventureSeries->getSelected();
		if (sIdx >= 0 && sIdx < (int)adventureSeriesList.size())
			prevSeriesId = adventureSeriesList[sIdx].id;
	}
	s_advRestoreArcId = -1;
	if (cbAdventureArc) {
		int aIdx = cbAdventureArc->getSelected();
		if (aIdx >= 0 && aIdx < (int)adventureArcList.size())
			s_advRestoreArcId = adventureArcList[aIdx].id;
	}
	s_advRestoreNpcId = -1;
	{
		int nIdx = lstAdventureNPC ? lstAdventureNPC->getSelected() : -1;
		if (nIdx < 0 && cbAdventureNPC)
			nIdx = cbAdventureNPC->getSelected();
		if (nIdx >= 0 && nIdx < (int)adventureNpcList.size())
			s_advRestoreNpcId = adventureNpcList[nIdx].id;
	}
	int prevDifficulty = cbAdventureDifficulty ? cbAdventureDifficulty->getSelected() : -1;

	adventureSeriesList.clear();
	cbAdventureSeries->clear();

	// Check background texture
	auto bgTex = driver->getTexture("textures/bg_adventure.png");
	if(!bgTex) bgTex = driver->getTexture("textures/characters/bg_adventure.png");
	if(bgTex && imgAdventureBg) {
		imgAdventureBg->setImage(bgTex);
		imgAdventureBg->setVisible(true);
	}

	// Fetch Series from REST API
	try {
		auto json = FetchAdventureApi("/api/series");
		if (json.contains("series") && json["series"].is_array()) {
			for (const auto& item : json["series"]) {
				AdventureSeriesInfo s;
				s.id = SafeJsonInt(item, "Id", SafeJsonInt(item, "id", 0));
				s.name = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "Name", SafeJsonStr(item, "name", "")));
				s.code = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "Code", SafeJsonStr(item, "code", "")));
				s.imageFile = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "ImageFile", SafeJsonStr(item, "imageFile", "")));
				s.imagePath = Utils::ToUnicodeIfNeeded(SafeJsonStr(item, "ImagePath", SafeJsonStr(item, "imagePath", "")));
				adventureSeriesList.push_back(std::move(s));
			}
		}
	} catch(...) {}

	// Fallback Series if offline
	if (adventureSeriesList.empty()) {
		static const struct { int id; const wchar_t* name; const wchar_t* code; const wchar_t* img; } fbSeries[] = {
			{1, L"Yu-Gi-Oh! Duel Monsters", L"DM", L"logo_dm.png"},
			{2, L"Yu-Gi-Oh! GX", L"GX", L"logo_gx.png"},
			{3, L"Yu-Gi-Oh! 5D's", L"5DS", L"logo_5ds.png"},
			{4, L"Yu-Gi-Oh! ZEXAL", L"ZEXAL", L"logo_zexal.png"},
			{5, L"Yu-Gi-Oh! ARC-V", L"ARCV", L"logo_arcv.png"},
			{6, L"Yu-Gi-Oh! VRAINS", L"VRAINS", L"logo_vrains.png"},
			{7, L"Yu-Gi-Oh! SEVENS", L"SEVENS", L"logo_sevens.png"}
		};
		for (const auto& fb : fbSeries) {
			AdventureSeriesInfo s;
			s.id = fb.id;
			s.name = fb.name;
			s.code = fb.code;
			s.imageFile = fb.img;
			s.imagePath = epro::format(L"textures/series/{}", fb.img);
			adventureSeriesList.push_back(std::move(s));
		}
	}

	for (size_t i = 0; i < adventureSeriesList.size(); ++i) {
		cbAdventureSeries->addItem(adventureSeriesList[i].name.c_str(), (int)i);
	}
	if (cbAdventureSeries->getItemCount() > 0) {
		int serSel = 0;
		if (prevSeriesId >= 0) {
			for (size_t i = 0; i < adventureSeriesList.size(); ++i) {
				if (adventureSeriesList[i].id == prevSeriesId) {
					serSel = (int)i;
					break;
				}
			}
		}
		cbAdventureSeries->setSelected(serSel);
	}

	RefreshDeck(cbAdventureUserDeck);
	if (!gGameConfig->lastdeck.empty()) {
	{
		std::wstring preferred = (isLoggedIn && !activeUserDeckName.empty()) ? activeUserDeckName : gGameConfig->lastdeck;
		for (size_t d = 0; d < cbAdventureUserDeck->getItemCount(); ++d) {
			if (preferred == cbAdventureUserDeck->getItem(d)) {
				cbAdventureUserDeck->setSelected((int)d);
				break;
			}
		}
	}
	}

	ApplyAdventureSelectFont(cbAdventureSeries);
	ApplyAdventureSelectFont(cbAdventureArc);
	ApplyAdventureSelectFont(cbAdventureUserDeck);
	ApplyAdventureSelectFont(cbAdventureDifficulty);

	OnAdventureSeriesChanged();
	s_advRestoreArcId = -1;
	s_advRestoreNpcId = -1;
	if (prevDifficulty >= 0 && cbAdventureDifficulty && prevDifficulty < (int)cbAdventureDifficulty->getItemCount()) {
		cbAdventureDifficulty->setSelected(prevDifficulty);
	}
}

void Game::StartAdventureDuel() {
	int npcIdx = lstAdventureNPC ? lstAdventureNPC->getSelected() : -1;
	if (npcIdx < 0 && cbAdventureNPC)
		npcIdx = cbAdventureNPC->getSelected();

	if (npcIdx < 0 || npcIdx >= (int)adventureNpcList.size()) {
		PopupMessage(L"Por favor selecciona un oponente del catálogo.");
		return;
	}
	int deckIdx = cbAdventureUserDeck->getSelected();
	if (deckIdx < 0) {
		PopupMessage(L"Por favor selecciona tu Deck.");
		return;
	}

	selectedAdventureBot = npcIdx;
	selectedAdventureUserDeckName = cbAdventureUserDeck->getItem(deckIdx);

	const auto& npc = adventureNpcList[npcIdx];
	int diff = cbAdventureDifficulty ? cbAdventureDifficulty->getSelected() : 0;
	bool isLeyenda = (diff == 1);
	if (isLoggedIn && !isPlayerAdmin) {
		if (playerLevel < npc.level) {
			PopupMessage(epro::format(L"Necesitas Nivel {} para retar a {} (tu nivel: {}).", npc.level, npc.name, playerLevel));
			return;
		}
		std::wstring challengeErr;
		if (!ValidateNpcChallengeOnServer(npc.id, isLeyenda, challengeErr)) {
			PopupMessage(challengeErr);
			return;
		}
	}
	selectedAdventureNPCName = npc.name;
	std::wstring deckToUse = (diff == 1 && !npc.deckFileHard.empty()) ? npc.deckFileHard : npc.deckFile;
	if (deckToUse.empty()) {
		deckToUse = npc.deckFile;
	}
	selectedAdventureBotDeckName = deckToUse;
	if (selectedAdventureBotDeckName.size() > 4 && 
	    selectedAdventureBotDeckName.substr(selectedAdventureBotDeckName.size() - 4) == L".ydk") {
		selectedAdventureBotDeckName = selectedAdventureBotDeckName.substr(0, selectedAdventureBotDeckName.size() - 4);
	}

	// Pre-set Banlist 2026.10
	adventureLFListHash = 0;
	for (const auto& lf : gdeckManager->_lfList) {
		if (lf.listName.find(L"2026.10") != std::wstring::npos) {
			adventureLFListHash = lf.hash;
			break;
		}
	}

	isAdventureMode = true;
	isHostingOnline = false;

	{
		DuelClient::StopClient();
		auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
		uint32_t rnd = static_cast<uint32_t>(std::rand() % 9000 + 1000);
		std::string roomPass = epro::format("ADV_{}_{}", nowMs, rnd);
		dInfo.secret.pass = BufferIO::DecodeUTF8(roomPass);

		bool connected = false;
		try {
			auto parsed = epro::Host::resolve(L"anidimension.online", L"7911");
			connected = DuelClient::StartClient(parsed.address, parsed.port, 0, true);
		} catch(...) {
			connected = false;
		}
		if(!connected) {
			try {
				auto parsedFallback = epro::Host::resolve(L"66.92.168.136", L"7911");
				connected = DuelClient::StartClient(parsedFallback.address, parsedFallback.port, 0, true);
			} catch(...) {
				connected = false;
			}
		}
		if(!connected) {
			PopupMessage(L"No se pudo conectar al servidor de duelos (anidimension.online:7911).");
			isAdventureMode = false;
			return;
		}
		DuelClient::is_local_host = false;
	}

	// Keep adventure mode window visible until duel starts to avoid empty screens and ghost windows
	btnAdventureDuel->setEnabled(false);
	stAdventureNPCDeck->setText(L"Iniciando duelo...");
}

void Game::SpawnRemoteAdventureBot() {
	uint32_t roomId = dInfo.secret.game_id;
	std::string roomPass = BufferIO::EncodeUTF8(dInfo.secret.pass);
	std::string botDeck = BufferIO::EncodeUTF8(selectedAdventureBotDeckName);
	if(botDeck.empty())
		botDeck = "Skull servant 2026";
	std::string fallbackDeck;
	if(selectedAdventureBot >= 0 && selectedAdventureBot < (int)adventureNpcList.size()) {
		fallbackDeck = BufferIO::EncodeUTF8(adventureNpcList[selectedAdventureBot].deckFile);
	}
	std::string botName = BufferIO::EncodeUTF8(selectedAdventureNPCName);
	if(botName.empty() && selectedAdventureBot >= 0 && selectedAdventureBot < (int)adventureNpcList.size()) {
		botName = BufferIO::EncodeUTF8(adventureNpcList[selectedAdventureBot].name);
	}
	if(botName.empty())
		botName = "Duelista NPC";

	std::string caPath = gGameConfig ? gGameConfig->ssl_certificate_path : "";

	epro::thread([roomId, roomPass, botDeck, fallbackDeck, botName, caPath]() {
		nlohmann::json bodyJson = {
			{ "roomId", roomId },
			{ "roomPass", roomPass },
			{ "botDeck", botDeck },
			{ "fallbackDeck", fallbackDeck },
			{ "botName", botName },
			{ "version", CLIENT_VERSION }
		};
		std::string payload = bodyJson.dump();

		std::vector<std::string> endpoints = {
			"https://anidimension.online/api/adventure/spawn_bot",
			"http://66.92.168.136:8080/api/adventure/spawn_bot"
		};

		for(const auto& url : endpoints) {
			auto curl = curl_easy_init();
			if(!curl) continue;

			struct curl_slist* headers = nullptr;
			headers = curl_slist_append(headers, "Content-Type: application/json");

			std::string resp;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
			curl_easy_setopt(curl, CURLOPT_POST, 1L);
			curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
			curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			if(!caPath.empty() && Utils::FileExists(Utils::ToPathString(caPath))) {
				curl_easy_setopt(curl, CURLOPT_CAINFO, caPath.c_str());
			} else {
				curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			}

			CURLcode res = curl_easy_perform(curl);
			long httpCode = 0;
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
			curl_slist_free_all(headers);
			curl_easy_cleanup(curl);

			if(res == CURLE_OK && httpCode >= 200 && httpCode < 300) {
				break;
			}
		}
	}).detach();
}

void Game::LoadSpanishCardTextsAsync() {
	if(spanishCardTextsStarted.exchange(true))
		return;

	auto parseJsonString = [this](const std::string& resp) -> bool {
		auto j = nlohmann::json::parse(resp, nullptr, false);
		if(!j.is_discarded() && j.is_object()) {
			std::unordered_map<uint32_t, std::wstring> parsed;
			parsed.reserve(j.size());
			for(auto it = j.begin(); it != j.end(); ++it) {
				if(!it.value().is_string()) continue;
				try {
					uint32_t passcode = static_cast<uint32_t>(std::stoul(it.key()));
					std::wstring wdesc = BufferIO::DecodeUTF8(it.value().get<std::string>());
					if(!wdesc.empty()) {
						parsed.emplace(passcode, std::move(wdesc));
					}
				} catch(...) {}
			}
			if(!parsed.empty()) {
				std::lock_guard<epro::mutex> lk(spanishCardTextsMutex);
				spanishCardTexts.swap(parsed);
				spanishCardTextsLoaded = true;
				return true;
			}
		}
		return false;
	};

	if(filesystem) {
		auto* localFile = filesystem->createAndOpenFile("config/cards_es.json");
		if(localFile) {
			size_t sz = localFile->getSize();
			if(sz > 0) {
				std::string buf;
				buf.resize(sz);
				localFile->read(&buf[0], sz);
				localFile->drop();
				parseJsonString(buf);
			} else {
				localFile->drop();
			}
		}
	}
	if(!spanishCardTextsLoaded.load()) {
		std::ifstream in("config/cards_es.json", std::ios::binary);
		if(in) {
			std::string buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			if(!buf.empty()) {
				parseJsonString(buf);
			}
		}
	}

	std::string caPath = gGameConfig ? gGameConfig->ssl_certificate_path : "";
	epro::thread([this, caPath, parseJsonString]() {
		std::vector<std::string> endpoints = {
			"https://anidimension.online/api/cards/es",
			"http://66.92.168.136:8080/api/cards/es"
		};
		for(const auto& url : endpoints) {
			auto curl = curl_easy_init();
			if(!curl) continue;
			std::string resp;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 25L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			if(!caPath.empty() && Utils::FileExists(Utils::ToPathString(caPath))) {
				curl_easy_setopt(curl, CURLOPT_CAINFO, caPath.c_str());
			} else {
				curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			}
			CURLcode res = curl_easy_perform(curl);
			long httpCode = 0;
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
			curl_easy_cleanup(curl);
			if(res == CURLE_OK && httpCode >= 200 && httpCode < 300 && !resp.empty()) {
				if(parseJsonString(resp)) {
					break;
				}
			}
		}
	}).detach();
}

std::wstring Game::GetSpanishCardText(uint32_t code) {
	if(!spanishCardTextsStarted.load()) {
		LoadSpanishCardTextsAsync();
	}
	if(!spanishCardTextsLoaded.load())
		return L"";
	std::lock_guard<epro::mutex> lk(spanishCardTextsMutex);
	auto it = spanishCardTexts.find(code);
	if(it != spanishCardTexts.end())
		return it->second;
	auto cd = gDataManager->GetCardData(code);
	if(cd && cd->alias) {
		auto itAlias = spanishCardTexts.find(cd->alias);
		if(itAlias != spanishCardTexts.end())
			return itAlias->second;
	}
	return L"";
}

void Game::ResizeLoginScreen() {
	if(!wLogin)
		return;
	const int W = (int)window_size.Width;
	const int H = (int)window_size.Height;
	if(W <= 0 || H <= 0)
		return;

	wLogin->setRelativePosition(irr::core::recti(0, 0, W, H));
	if(imgLoginBg)
		imgLoginBg->setRelativePosition(irr::core::recti(0, 0, W, H));

	const int cardW = std::max(Scale(310), std::min(Scale(380), (int)(W * 0.34f)));
	const int pad = Scale(24);
	const int innerW = cardW - 2 * pad;
	const int titleH = Scale(34);
	const int lblH = Scale(22);
	const int inputH = Scale(38);
	const int statusH = Scale(52);
	const int btnH = Scale(40);
	const int cardH = Scale(20) + titleH + Scale(16) + lblH + Scale(4) + inputH + Scale(12) + lblH + Scale(4) + inputH + Scale(12) + statusH + Scale(14) + btnH + Scale(22);
	const int cardX = W - cardW - std::max(Scale(32), (int)(W * 0.045f));
	const int cardY = std::max(Scale(24), (H - cardH) / 2);

	if(wLoginCard)
		wLoginCard->setRelativePosition(irr::core::recti(cardX, cardY, cardX + cardW, cardY + cardH));

	if(imgLoginDragonLeft) imgLoginDragonLeft->setVisible(false);
	if(imgLoginDragonRight) imgLoginDragonRight->setVisible(false);

	int y = Scale(20);
	if(stLoginTitle) {
		stLoginTitle->setRelativePosition(irr::core::recti(pad, y, pad + innerW, y + titleH));
		y += titleH + Scale(16);
	}
	if(stLoginUserLbl) {
		stLoginUserLbl->setRelativePosition(irr::core::recti(pad, y, pad + innerW, y + lblH));
		y += lblH + Scale(4);
	}
	if(ebLoginUser) {
		ebLoginUser->setRelativePosition(irr::core::recti(pad, y, pad + innerW, y + inputH));
		y += inputH + Scale(10);
	}
	if(stLoginPassLbl) {
		stLoginPassLbl->setRelativePosition(irr::core::recti(pad, y, pad + innerW, y + lblH));
		y += lblH + Scale(4);
	}
	if(ebLoginPass) {
		ebLoginPass->setRelativePosition(irr::core::recti(pad, y, pad + innerW, y + inputH));
		y += inputH + Scale(8);
	}
	if(stLoginStatus) {
		stLoginStatus->setRelativePosition(irr::core::recti(pad, y, pad + innerW, y + statusH));
		y += statusH + Scale(10);
	}
	const int submitW = (int)(innerW * 0.56f);
	const int gapBtn = Scale(12);
	if(btnLoginSubmit)
		btnLoginSubmit->setRelativePosition(irr::core::recti(pad, y, pad + submitW, y + btnH));
	if(btnLoginExit)
		btnLoginExit->setRelativePosition(irr::core::recti(pad + submitW + gapBtn, y, pad + innerW, y + btnH));
}

void Game::SetLobbyBannerIndex(int idx) {
	if(lobbyBannerTextures.empty()) {
		if(btnLobbyBannerPrev) btnLobbyBannerPrev->setVisible(false);
		if(btnLobbyBannerNext) btnLobbyBannerNext->setVisible(false);
		if(stLobbyBannerDots) stLobbyBannerDots->setVisible(false);
		return;
	}
	int n = (int)lobbyBannerTextures.size();
	lobbyBannerIndex = ((idx % n) + n) % n;
	if(imgLobbyBanner) imgLobbyBanner->setImage(lobbyBannerTextures[lobbyBannerIndex]);
	lastLobbyBannerSwitch = std::chrono::steady_clock::now();
	if(stLobbyBannerDots) {
		std::wstring dots;
		for(int i = 0; i < n; ++i) {
			if(i > 0) dots += L"  ";
			dots += (i == lobbyBannerIndex) ? L"\u25CF" : L"\u25CB";
		}
		stLobbyBannerDots->setText(dots.c_str());
	}
}
void Game::OpenLobbyLogsModal() {
	if(!wLobbyLogsModal || !lstLobbyLogs) return;
	lstLobbyLogs->clear();
	std::vector<LobbyLogEntry> logsCopy;
	{
		std::lock_guard<std::mutex> lk(lobbyStatsMutex);
		logsCopy = lobbyLogs;
	}
	if(logsCopy.empty()) {
		lstLobbyLogs->addItem(L"Aun no hay registros de actividad recientes.");
	} else {
		const size_t maxLogs = std::min<size_t>(logsCopy.size(), 10);
		for(size_t i = 0; i < maxLogs; ++i) {
			std::wstring line = logsCopy[i].time.empty()
				? logsCopy[i].text
				: (L"[" + logsCopy[i].time + L"]  " + logsCopy[i].text);
			irr::u32 idx = lstLobbyLogs->addItem(line.c_str());
			lstLobbyLogs->setItemOverrideColor(idx, irr::gui::EGUI_LBC_TEXT, irr::video::SColor(255, 226, 232, 240));
		}
	}
	ResizeMainMenuScreen();
	wLobbyLogsModal->setVisible(true);
	env->getRootGUIElement()->bringToFront(wLobbyLogsModal);
}
void Game::ResizeMainMenuScreen() {
	if(!wMainMenu)
		return;
	const int W = (int)window_size.Width;
	const int H = (int)window_size.Height;
	if(W <= 0 || H <= 0)
		return;

	wMainMenu->setRelativePosition(irr::core::recti(0, 0, W, H));
	if(imgMainMenuBg) {
		imgMainMenuBg->setRelativePosition(irr::core::recti(0, 0, W, H));
		imgMainMenuBg->setVisible(true);
	}

	const int navH = Scale(48);
	const int padX = std::max(Scale(16), (int)(W * 0.030f));
	const int bottomPad = std::max(Scale(12), (int)(H * 0.024f));

	// Hide bottom 4 feature cards so Lobby uses full vertical space cleanly
	for(int fi = 0; fi < 4; ++fi) {
		if(wFeatureCards[fi]) wFeatureCards[fi]->setVisible(false);
	}

	// Welcome Title at top left - fully visible, not cut off!
	const int welcomeY = navH + Scale(8);
	if(stLobbyWelcomeTitle) {
		stLobbyWelcomeTitle->setRelativePosition(irr::core::recti(padX, welcomeY, padX + Scale(450), welcomeY + Scale(28)));
		stLobbyWelcomeTitle->setText(L"BIENVENIDO AL MULTIVERSO");
		stLobbyWelcomeTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
		if(loginTitleFont) stLobbyWelcomeTitle->setOverrideFont(loginTitleFont);
		stLobbyWelcomeTitle->setVisible(true);
		wMainMenu->bringToFront(stLobbyWelcomeTitle);
	}

	// Bottom action bar heights
	const int duelBtnH = Scale(46);
	const int normBtnH = Scale(38);
	const int btnRowY = H - bottomPad - duelBtnH;

	// Content area vertical boundaries (starts cleanly under welcome title)
	const int contentY = welcomeY + Scale(48);
	const int contentBottomY = btnRowY - Scale(8);
	const int contentH = std::max(Scale(180), contentBottomY - contentY);

	// Right column width and position
	const int rightW = std::max(Scale(480), std::min(Scale(580), (int)(W * 0.50f)));
	const int rightX = W - padX - rightW;

	// Server status line above right column
	if(stServerStatusLine)
		stServerStatusLine->setRelativePosition(irr::core::recti(rightX, welcomeY, rightX + rightW, welcomeY + Scale(20)));

	const int leftTotalW = rightX - padX - Scale(16);

	// 1. Left Container: Avatar Card (no pedestal) + Name & Level
	const int avBoxW = std::max(Scale(230), (int)((W - 2 * padX) * 0.27f));
	const int avBoxH = contentH;
	if(imgLobbyAvatarBase) imgLobbyAvatarBase->setVisible(false);
	if(wLobbyAvatarPanel) {
		wLobbyAvatarPanel->setRelativePosition(irr::core::recti(padX, contentY, padX + avBoxW, contentY + avBoxH));
		wLobbyAvatarPanel->setVisible(true);
	}
	const int labelAreaH = Scale(34);
	const int labelGap = Scale(6);
	const int frameH = std::max(Scale(140), avBoxH - labelAreaH - labelGap);
	const int maxAvH = std::max(Scale(100), (int)(frameH * 0.78f));
	const int maxAvW = std::max(Scale(100), (int)(avBoxW * 0.74f));
	int avH = maxAvH;
	int avW = (int)(avH * 0.72f);
	if(imgLobbyAvatar && imgLobbyAvatar->getImage()) {
		auto osz = imgLobbyAvatar->getImage()->getOriginalSize();
		if(osz.Width > 0 && osz.Height > 0)
			avW = (int)((double)avH * osz.Width / osz.Height);
	}
	if(avW > maxAvW) {
		if(avW > 0) avH = (int)((double)avH * maxAvW / avW);
		avW = maxAvW;
	}
	const int avX = (avBoxW - avW) / 2;
	const int avY = (frameH - avH) / 2;
	if(imgLobbyAvatarBg) {
		imgLobbyAvatarBg->setRelativePosition(irr::core::recti(0, 0, avBoxW, frameH));
		if(wLobbyAvatarPanel) wLobbyAvatarPanel->sendToBack(imgLobbyAvatarBg);
	}
	if(imgLobbyAvatar) {
		imgLobbyAvatar->setRelativePosition(irr::core::recti(avX, avY, avX + avW, avY + avH));
	}
	if(stLobbyPlayerName) {
		stLobbyPlayerName->setRelativePosition(irr::core::recti(Scale(2), frameH + labelGap, avBoxW - Scale(102), avBoxH));
	}
	if(stLobbyPlayerLevel) {
		stLobbyPlayerLevel->setRelativePosition(irr::core::recti(avBoxW - Scale(96), frameH + labelGap, avBoxW - Scale(2), avBoxH));
	}
	// Right Container: Dynamic Promotional Banner
	const int bannerX = padX + avBoxW + Scale(16);
	const int bannerW = std::max(Scale(320), W - padX - bannerX);
	if(stServerStatusLine) {
		stServerStatusLine->setRelativePosition(irr::core::recti(bannerX, welcomeY, bannerX + bannerW, welcomeY + Scale(20)));
	}
	if(wLobbyBannerPanel) {
		wLobbyBannerPanel->setRelativePosition(irr::core::recti(bannerX, contentY, bannerX + bannerW, contentY + contentH));
		wLobbyBannerPanel->setVisible(true);
	}
	const int equalPad = std::max(Scale(12), std::min(bannerW, contentH) * 22 / 1000);
	const int bPadX = bannerW * 45 / 1000 + equalPad;
	const int bPadY = contentH * 65 / 1000 + equalPad;
	if(imgLobbyBanner) {
		imgLobbyBanner->setRelativePosition(irr::core::recti(bPadX, bPadY, bannerW - bPadX, contentH - bPadY));
	}
	const bool showCarousel = lobbyBannerTextures.size() > 1;
	const int navBtnW = Scale(30), navBtnH = Scale(46);
	const int navBtnY = (contentH - navBtnH) / 2;
	if(btnLobbyBannerPrev) {
		btnLobbyBannerPrev->setRelativePosition(irr::core::recti(bPadX + Scale(6), navBtnY, bPadX + Scale(6) + navBtnW, navBtnY + navBtnH));
		btnLobbyBannerPrev->setVisible(showCarousel);
		if(wLobbyBannerPanel) wLobbyBannerPanel->bringToFront(btnLobbyBannerPrev);
	}
	if(btnLobbyBannerNext) {
		btnLobbyBannerNext->setRelativePosition(irr::core::recti(bannerW - bPadX - Scale(6) - navBtnW, navBtnY, bannerW - bPadX - Scale(6), navBtnY + navBtnH));
		btnLobbyBannerNext->setVisible(showCarousel);
		if(wLobbyBannerPanel) wLobbyBannerPanel->bringToFront(btnLobbyBannerNext);
	}
	if(stLobbyBannerDots) {
		stLobbyBannerDots->setRelativePosition(irr::core::recti(bannerW / 2 - Scale(80), contentH - bPadY - Scale(22), bannerW / 2 + Scale(80), contentH - bPadY - Scale(2)));
		stLobbyBannerDots->setVisible(showCarousel);
		if(wLobbyBannerPanel) wLobbyBannerPanel->bringToFront(stLobbyBannerDots);
	}
	int baseH = 0, baseY = 0;

	// Gift indicator below avatar pedestal
	const int giftSz = Scale(24);
	const int giftY = std::min(H - Scale(28), (baseY > 0 ? baseY + baseH + Scale(2) : avY + avH + Scale(8)));
	if(imgLobbyPendingGift)
		imgLobbyPendingGift->setRelativePosition(irr::core::recti(avX, giftY, avX + giftSz, giftY + giftSz));
	if(stLobbyAvatarPendingGift)
		stLobbyAvatarPendingGift->setRelativePosition(irr::core::recti(avX + giftSz + Scale(6), giftY, avX + avW + Scale(120), giftY + giftSz));

	// 2. Center Column: Player Stats Card (wLobbyPlayerCard) - wider, moved to the right, taller with enlarged VIP
	const int infoX = avX + avW + Scale(44);
	const int infoW = std::min(Scale(340), leftTotalW - (infoX - padX));
	const int panelY = contentY;

	if(wLobbyPlayerCard && wLobbyPlayerCard->isVisible()) {
		const int ipPadX = Scale(16);
		int iy = Scale(12);

		if(stLobbyPlayerName) {
			stLobbyPlayerName->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(28)));
			iy += Scale(34);
		}
		if(stLobbyPlayerLevel) {
			stLobbyPlayerLevel->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(20)));
			iy += Scale(32);
		}
		if(wLobbyPlayerCard && wLobbyPlayerCard->isVisible() && stLobbyExpTrack) {
			const int expTrackW = infoW - 2 * ipPadX;
			stLobbyExpTrack->setRelativePosition(irr::core::recti(ipPadX, iy, ipPadX + expTrackW, iy + Scale(8)));
			iy += Scale(14);
		}
		if(stLobbyExpText) {
			stLobbyExpText->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(20)));
			iy += Scale(22);
		}
		if(stLobbyPvpStats) {
			stLobbyPvpStats->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(20)));
			iy += Scale(22);
		}
		if(stLobbyNpcStats) {
			stLobbyNpcStats->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(20)));
			iy += Scale(22);
		}
		if(stLobbyMedallasCount) {
			stLobbyMedallasCount->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(20)));
			iy += Scale(22);
		}
		if(stLobbyClanName) {
			stLobbyClanName->setRelativePosition(irr::core::recti(ipPadX, iy, infoW - ipPadX, iy + Scale(20)));
			iy += Scale(24);
		}
		if(stLobbyStarShips) stLobbyStarShips->setVisible(false);
		if(stLobbyCristales) stLobbyCristales->setVisible(false);

		int vipW = Scale(156);
		int vipH = Scale(176);
		int vipX = (infoW - vipW) / 2;
		int vipY = iy + Scale(10);
		if(imgLobbyVip) {
			imgLobbyVip->setRelativePosition(irr::core::recti(vipX, vipY, vipX + vipW, vipY + vipH));
		}
		const int panelH = vipY + vipH + Scale(16);
		wLobbyPlayerCard->setRelativePosition(irr::core::recti(infoX, panelY, infoX + infoW, panelY + panelH));
		wLobbyPlayerCard->setVisible(false);
	}
	if(imgLobbyMedal) imgLobbyMedal->setVisible(false);
	if(stLobbyMedalTitle) stLobbyMedalTitle->setVisible(false);

	// 3. Right Column: 4 blocks with generous padding and height
	const int blkPad = Scale(12);
	const int blkGap = Scale(6);
	int ry = contentY;

	const int bonusH = Scale(128);
	if(wLobbyBonusCard) {
		wLobbyBonusCard->setRelativePosition(irr::core::recti(rightX, ry, rightX + rightW, ry + bonusH));
		if(stLobbyBonusHeader)
			stLobbyBonusHeader->setRelativePosition(irr::core::recti(blkPad, Scale(8), rightW - blkPad, Scale(32)));
		for(int bi = 0; bi < 4; ++bi) {
			if(stLobbyBonusVals[bi])
				stLobbyBonusVals[bi]->setRelativePosition(irr::core::recti(blkPad, Scale(34) + bi * Scale(22), rightW - blkPad, Scale(54) + bi * Scale(22)));
		}
		ry += bonusH + blkGap;
	}

	const int top3H = Scale(108);
	if(wLobbyTop3Card) {
		wLobbyTop3Card->setRelativePosition(irr::core::recti(rightX, ry, rightX + rightW, ry + top3H));
		if(stLobbyTop3Header)
			stLobbyTop3Header->setRelativePosition(irr::core::recti(blkPad, Scale(8), rightW - blkPad, Scale(32)));
		for(int ti = 0; ti < 3; ++ti) {
			if(stTop3Line[ti])
				stTop3Line[ti]->setRelativePosition(irr::core::recti(blkPad, Scale(34) + ti * Scale(22), rightW - blkPad, Scale(54) + ti * Scale(22)));
		}
		ry += top3H + blkGap;
	}

	const int evH = Scale(88);
	if(wLobbyEventCard) {
		wLobbyEventCard->setRelativePosition(irr::core::recti(rightX, ry, rightX + rightW, ry + evH));
		if(stLobbyEventHeader)
			stLobbyEventHeader->setRelativePosition(irr::core::recti(blkPad, Scale(8), rightW - blkPad, Scale(32)));
		if(stLobbyPuzzleEvent)
			stLobbyPuzzleEvent->setRelativePosition(irr::core::recti(blkPad, Scale(34), rightW - blkPad, Scale(56)));
		if(stLobbyOrbesEvent)
			stLobbyOrbesEvent->setRelativePosition(irr::core::recti(blkPad, Scale(58), rightW - blkPad, Scale(80)));
		ry += evH + blkGap;
	}

	// Block 5: Logs (3 rows with italic text, word wrap, and smaller date/time)
	if(wLobbyActivityCard) {
		int actY = ry;
		int actH = std::max(Scale(146), contentBottomY - actY);
		wLobbyActivityCard->setRelativePosition(irr::core::recti(rightX, actY, rightX + rightW, actY + actH));
		if(stLobbyActivityHeader)
			stLobbyActivityHeader->setRelativePosition(irr::core::recti(blkPad, Scale(8), rightW - blkPad, Scale(32)));
		const int logRowH = Scale(38);
		const int rowGap = Scale(42);
		const int timeW = Scale(82);
		const int timeH = Scale(18);
		for(int li = 0; li < 3; ++li) {
			const int rowY = Scale(34) + li * rowGap;
			if(stLobbyLogText[li])
				stLobbyLogText[li]->setRelativePosition(irr::core::recti(blkPad, rowY, rightW - blkPad - timeW - Scale(6), rowY + logRowH));
			if(stLobbyLogTime[li])
				stLobbyLogTime[li]->setRelativePosition(irr::core::recti(rightW - blkPad - timeW, rowY, rightW - blkPad, rowY + timeH));
		}
		if(stLobbyActivityText)
			stLobbyActivityText->setVisible(false);
	}

	// 4. Bottom Row Action Buttons:
	// - Grouped together adjacent to Duelo Rápido at the bottom right
	const int duelBtnW = Scale(180);
	const int normBtnW = Scale(110);
	const int normBtnGap = Scale(10);
	const int btnYNorm = btnRowY + (duelBtnH - normBtnH) / 2;

	// Duelo Rápido at the far right
	const int quickDuelX = W - padX - duelBtnW;
	if(btnLobbyQuickDuel)
		btnLobbyQuickDuel->setRelativePosition(irr::core::recti(quickDuelX, btnRowY, W - padX, btnRowY + duelBtnH));

	// Group Deck, Eventos, Tienda, Repeticiones, and Tutoriales to the left of Duelo Rápido
	int curBtnR = quickDuelX - normBtnGap;
	if(btnLobbyDeck) {
		btnLobbyDeck->setRelativePosition(irr::core::recti(curBtnR - normBtnW, btnYNorm, curBtnR, btnYNorm + normBtnH));
		curBtnR -= (normBtnW + normBtnGap);
	}
	if(btnLobbyEvents) {
		btnLobbyEvents->setRelativePosition(irr::core::recti(curBtnR - normBtnW, btnYNorm, curBtnR, btnYNorm + normBtnH));
		curBtnR -= (normBtnW + normBtnGap);
	}
	if(btnLobbyStore) {
		btnLobbyStore->setRelativePosition(irr::core::recti(curBtnR - normBtnW, btnYNorm, curBtnR, btnYNorm + normBtnH));
		curBtnR -= (normBtnW + normBtnGap);
	}
	if(btnLobbyReplays) {
		const irr::s32 repW = Scale(135);
		btnLobbyReplays->setRelativePosition(irr::core::recti(curBtnR - repW, btnYNorm, curBtnR, btnYNorm + normBtnH));
		curBtnR -= (repW + normBtnGap);
	}
	if(btnLobbyTutorials) {
		btnLobbyTutorials->setRelativePosition(irr::core::recti(curBtnR - normBtnW, btnYNorm, curBtnR, btnYNorm + normBtnH));
		curBtnR -= (normBtnW + normBtnGap);
	}
	if(btnLobbyUnlimitedDeck) {
		btnLobbyUnlimitedDeck->setVisible(dueloSinLimiteActivo);
		if(dueloSinLimiteActivo) {
			const irr::s32 unlW = Scale(145);
			btnLobbyUnlimitedDeck->setRelativePosition(irr::core::recti(curBtnR - unlW, btnYNorm, curBtnR, btnYNorm + normBtnH));
			curBtnR -= (unlW + normBtnGap);
		}
	}
	if(btnLobbySettings) {
		btnLobbySettings->setRelativePosition(irr::core::recti(curBtnR - normBtnW, btnYNorm, curBtnR, btnYNorm + normBtnH));
		curBtnR -= (normBtnW + normBtnGap);
	}
	if(btnLobbyLogs) {
		btnLobbyLogs->setRelativePosition(irr::core::recti(curBtnR - normBtnW, btnYNorm, curBtnR, btnYNorm + normBtnH));
	}
	if(wLobbyLogsModal) {
		const int modalW = std::min(Scale(740), W - Scale(60));
		const int modalH = std::min(Scale(420), H - Scale(100));
		const int modalX = (W - modalW) / 2;
		const int modalY = (H - modalH) / 2;
		wLobbyLogsModal->setRelativePosition(irr::core::recti(modalX, modalY, modalX + modalW, modalY + modalH));
		if(stLobbyLogsTitle)
			stLobbyLogsTitle->setRelativePosition(irr::core::recti(Scale(16), Scale(12), modalW - Scale(16), Scale(42)));
		if(lstLobbyLogs) {
			lstLobbyLogs->setRelativePosition(irr::core::recti(Scale(18), Scale(50), modalW - Scale(18), modalH - Scale(62)));
			lstLobbyLogs->setItemHeight(Scale(30));
		}
		if(btnLobbyLogsClose) {
			const int cw = Scale(130), ch = Scale(36);
			btnLobbyLogsClose->setRelativePosition(irr::core::recti((modalW - cw) / 2, modalH - Scale(48), (modalW + cw) / 2, modalH - Scale(48) + ch));
		}
	}

	// Settings gear button at bottom-left corner
	if(wBtnSettings) {
		wBtnSettings->setRelativePosition(irr::core::recti(Scale(10), H - bottomPad - Scale(32), Scale(10) + Scale(32), H - bottomPad));
		wBtnSettings->setVisible(true);
	}

	ResizeTopNavBar();
}

void Game::ResizeTopNavBar() {
	if(!wTopNavBar) return;
	const int W = (int)window_size.Width;
	const int navH = Scale(48);
	wTopNavBar->setRelativePosition(irr::core::recti(0, 0, W, navH));
	if(pnlTopNavBorder)
		pnlTopNavBorder->setRelativePosition(irr::core::recti(0, navH - 2, W, navH));
	const int logoSz = Scale(30);
	if(imgTopNavLogo)
		imgTopNavLogo->setRelativePosition(irr::core::recti(Scale(14), (navH - logoSz) / 2, Scale(14) + logoSz, (navH + logoSz) / 2));
	const int brandW = Scale(140);
	if(stTopNavBrand)
		stTopNavBrand->setRelativePosition(irr::core::recti(Scale(48), 0, Scale(48) + brandW, navH));

	// Top Right: Currency bubbles for SS and CD
	const int bubbleH = Scale(32);
	const int bubbleW = Scale(115);
	const int bubbleY = (navH - bubbleH) / 2;
	const int cdX = W - Scale(14) - bubbleW;
	const int ssX = cdX - Scale(8) - bubbleW;

	if(imgTopNavSS)
		imgTopNavSS->setRelativePosition(irr::core::recti(ssX, bubbleY, ssX + bubbleW, bubbleY + bubbleH));
	if(stTopNavSS)
		stTopNavSS->setRelativePosition(irr::core::recti(ssX, bubbleY, ssX + bubbleW, bubbleY + bubbleH));
	if(imgTopNavCD)
		imgTopNavCD->setRelativePosition(irr::core::recti(cdX, bubbleY, cdX + bubbleW, bubbleY + bubbleH));
	if(stTopNavCD)
		stTopNavCD->setRelativePosition(irr::core::recti(cdX, bubbleY, cdX + bubbleW, bubbleY + bubbleH));

	// Nav buttons distributed between Brand and currency bubbles (5 items)
	const int navStartX = Scale(48) + brandW + Scale(10);
	const int navEndX = ssX - Scale(8);
	const int availW = std::max(Scale(300), navEndX - navStartX);
	const int gap = Scale(10);
	const int btnCount = 5;
	const int btnW = std::max(Scale(50), std::min(Scale(110), (availW - (btnCount - 1) * gap) / btnCount));
	const int btnH = Scale(32);
	const int btnY = (navH - btnH) / 2;
	int curX = navStartX;
	for(int i = 0; i < btnCount; ++i) {
		if(btnNavItems[i]) {
			btnNavItems[i]->setRelativePosition(irr::core::recti(curX, btnY, curX + btnW, btnY + btnH));
			btnNavItems[i]->setVisible(true);
		}
		curX += btnW + gap;
	}
	for(int i = btnCount; i < 8; ++i) {
		if(btnNavItems[i]) btnNavItems[i]->setVisible(false);
	}
}

void Game::ShowTopNavBar(bool show) {
	if(!wTopNavBar) return;
	if(show) {
		ResizeTopNavBar();
		wTopNavBar->setVisible(true);
		env->getRootGUIElement()->bringToFront(wTopNavBar);
	} else {
		wTopNavBar->setVisible(false);
	}
}

static nlohmann::json CallSessionApi(const std::string& endpoint, const std::string& token, const std::string& postJson = "");
void Game::LogoutToLogin() {
	std::string tokToClose = sessionToken;
	isLoggedIn = false;
	sessionToken.clear();
	if(!tokToClose.empty()) {
		epro::thread([tokToClose]() { CallSessionApi("/api/auth/logout", tokToClose, "{}"); }).detach();
	}
	loggedInUser.clear();
	playerCardCache.clear();
	ShowTopNavBar(false);
	HideAllEcosystemScreens();
	if(wBtnSettings) wBtnSettings->setVisible(false);
	if(wLogin) {
		ResizeLoginScreen();
		if(stLoginStatus) {
			stLoginStatus->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			stLoginStatus->setText(L"Sesi\u00F3n cerrada. Ingresa con tu cuenta de anidimension.online");
		}
		wLogin->setVisible(true);
		env->getRootGUIElement()->bringToFront(wLogin);
		env->setFocus(ebLoginUser ? static_cast<irr::gui::IGUIElement*>(ebLoginUser) : static_cast<irr::gui::IGUIElement*>(wLogin));
	}
}


static long long SafeJsonInt64(const nlohmann::json& j, const char* key, long long def = 0) {
	if(!j.contains(key)) return def;
	const auto& v = j[key];
	if(v.is_number_integer()) return v.get<long long>();
	if(v.is_number_float()) return (long long)v.get<double>();
	if(v.is_string()) {
		try { return std::stoll(v.get<std::string>()); } catch(...) {}
	}
	return def;
}

void Game::FetchLobbyStatsAsync() {
	const std::wstring curUser = loggedInUser;
	const std::string tok = sessionToken;
	std::thread([this, curUser, tok]() {
		auto t0 = std::chrono::steady_clock::now();
		nlohmann::json resp, rankResp, fullResp, profResp, puzResp, cardResp;
		int pingMs = 1;
		if(!tok.empty()) {
			auto boot = CallSessionApi("/api/lobby/bootstrap", tok, "");
			auto t1 = std::chrono::steady_clock::now();
			pingMs = (int)std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
			if(boot.contains("success") && boot["success"].is_boolean() && boot["success"].get<bool>()) {
				if(boot.contains("stats")) resp = boot["stats"];
				if(boot.contains("ranking")) rankResp = boot["ranking"];
				if(boot.contains("profileFull")) fullResp = boot["profileFull"];
				if(boot.contains("profile")) profResp = boot["profile"];
				if(boot.contains("puzzles")) puzResp = boot["puzzles"];
			} else {
				resp = FetchAdventureApi("/api/public/stats");
				rankResp = FetchAdventureApi("/api/ranking");
				fullResp = CallSessionApi("/api/profile/full", tok, "");
				profResp = CallSessionApi("/api/profile", tok, "");
				puzResp = CallSessionApi("/api/events/puzzles", tok, "");
			}
		} else {
			resp = FetchAdventureApi("/api/public/stats");
			auto t1 = std::chrono::steady_clock::now();
			pingMs = (int)std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
			rankResp = FetchAdventureApi("/api/ranking");
		}
		if(!curUser.empty() && (!fullResp.contains("success") || !fullResp["success"].get<bool>())) {
			std::string utf8Name = BufferIO::EncodeUTF8(curUser);
			std::string escName;
			for(unsigned char c : utf8Name) {
				if(isalnum(c) || c == '_' || c == '-' || c == '.') escName.push_back((char)c);
				else {
					char buf[4];
					snprintf(buf, sizeof(buf), "%%%02X", c);
					escName += buf;
				}
			}
			cardResp = FetchAdventureApi("/api/public/player-card?usuario=" + escName);
		}

		std::lock_guard<epro::mutex> lk(lobbyStatsMutex);
		if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
			lobbyPingMs = std::max(1, pingMs);
			lobbyTotalCuentas = SafeJsonInt(resp, "totalCuentas", 0);
			lobbyOnlineCuentas = SafeJsonInt(resp, "usuariosConectados", 0);
			lobbyTotalDuelosNpc = SafeJsonInt(resp, "totalDuelosNpc", 0);
			lobbyTotalDuelosPvp = SafeJsonInt(resp, "totalDuelosPvp", 0);
			lobbyTotalCartas = SafeJsonInt(resp, "totalCartas", 0);
			lobbyTotalNpcs = SafeJsonInt(resp, "totalNpcs", 0);
			if(resp.contains("latestActivity") && resp["latestActivity"].is_string()) {
				lobbyLatestActivity = BufferIO::DecodeUTF8(resp["latestActivity"].get<std::string>());
			}
			lobbyLogs.clear();
			if(resp.contains("latestLogs") && resp["latestLogs"].is_array()) {
				for(const auto& item : resp["latestLogs"]) {
					if(item.is_object()) {
						LobbyLogEntry entry;
						std::string txt = SafeJsonStr(item, "text", "");
						std::string tim = SafeJsonStr(item, "time", "");
						entry.text = BufferIO::DecodeUTF8(txt);
						entry.time = BufferIO::DecodeUTF8(tim);
						if(!entry.text.empty())
							lobbyLogs.push_back(entry);
					}
				}
			}
			if(lobbyLogs.empty() && !lobbyLatestActivity.empty()) {
				std::wstringstream wss(lobbyLatestActivity);
				std::wstring line;
				while(std::getline(wss, line)) {
					if(!line.empty()) {
						LobbyLogEntry entry;
						entry.text = line;
						lobbyLogs.push_back(entry);
					}
				}
			}
		}
		if(fullResp.contains("success") && fullResp["success"].is_boolean() && fullResp["success"].get<bool>() && fullResp.contains("user") && fullResp["user"].is_object()) {
			const auto& u = fullResp["user"];
			std::string uStr = SafeJsonStr(u, "Usuario", "");
			lobbyPlayerDisplayName = uStr.empty() ? curUser : BufferIO::DecodeUTF8(uStr);
			lobbyPlayerLevel = SafeJsonInt(u, "Nivel", playerLevel);
			lobbyPlayerExpPct = u.contains("PorcentajeNivel") && u["PorcentajeNivel"].is_number() ? u["PorcentajeNivel"].get<double>() : 0.0;
			lobbyPlayerExpInLevel = SafeJsonInt64(u, "ExpEnNivel", 0);
			lobbyPlayerExpNext = SafeJsonInt64(u, "ExpParaSubir", 100);
			lobbyPlayerStarShips = SafeJsonInt64(u, "StarShips", SafeJsonInt64(u, "starShips", playerStarShips));
			lobbyPlayerCristales = SafeJsonInt64(u, "CristalesDimensionales", SafeJsonInt64(u, "cristales", playerCristales));
			lobbyPlayerPvpDuels = SafeJsonInt(u, "DuelosPvp", 0);
			lobbyPlayerPvpWr = u.contains("WinratePvp") && u["WinratePvp"].is_number() ? u["WinratePvp"].get<double>() : 0.0;
			lobbyPlayerNpcDuels = SafeJsonInt(u, "DuelosNpc", 0);
			lobbyPlayerNpcWr = u.contains("WinrateNpc") && u["WinrateNpc"].is_number() ? u["WinrateNpc"].get<double>() : 0.0;
			lobbyPlayerAvatarFile = SafeJsonStr(u, "AvaArchivo", "AVA-001.png");
			bool vipAct = u.contains("VipActivo") && u["VipActivo"].is_boolean() && u["VipActivo"].get<bool>();
			lobbyPlayerVipName = vipAct ? SafeJsonStr(u, "VipNombre", "") : "";
			lobbyBonusExp = u.contains("TotalBonusExp") && u["TotalBonusExp"].is_number() ? u["TotalBonusExp"].get<double>() : 0.0;
			lobbyBonusSS = u.contains("TotalBonusStarShips") && u["TotalBonusStarShips"].is_number() ? u["TotalBonusStarShips"].get<double>() : 0.0;
			lobbyBonusLuck = u.contains("TotalBonusLuck") && u["TotalBonusLuck"].is_number() ? u["TotalBonusLuck"].get<double>() : 0.0;
			lobbyBonusAvaExp = u.contains("AvaTotalExp") && u["AvaTotalExp"].is_number() ? u["AvaTotalExp"].get<double>() : 0.0;
			lobbyBonusAvaSS = u.contains("AvaTotalSS") && u["AvaTotalSS"].is_number() ? u["AvaTotalSS"].get<double>() : 0.0;
			lobbyBonusAvaLuck = u.contains("AvaTotalLuck") && u["AvaTotalLuck"].is_number() ? u["AvaTotalLuck"].get<double>() : 0.0;
			lobbyBonusClanExp = u.contains("ClanExp") && u["ClanExp"].is_number() ? u["ClanExp"].get<double>() : 0.0;
			lobbyBonusClanSS = u.contains("ClanSS") && u["ClanSS"].is_number() ? u["ClanSS"].get<double>() : 0.0;
			lobbyBonusClanLuck = u.contains("ClanLuck") && u["ClanLuck"].is_number() ? u["ClanLuck"].get<double>() : 0.0;
			lobbyBonusMedExp = u.contains("MedExp") && u["MedExp"].is_number() ? u["MedExp"].get<double>() : 0.0;
			lobbyBonusMedSS = u.contains("MedSS") && u["MedSS"].is_number() ? u["MedSS"].get<double>() : 0.0;
			lobbyBonusMedLuck = u.contains("MedLuck") && u["MedLuck"].is_number() ? u["MedLuck"].get<double>() : 0.0;
			lobbyBonusVipExp = u.contains("VipExp") && u["VipExp"].is_number() ? u["VipExp"].get<double>() : 0.0;
			lobbyBonusVipSS = u.contains("VipSS") && u["VipSS"].is_number() ? u["VipSS"].get<double>() : 0.0;
			lobbyBonusVipLuck = u.contains("VipLuck") && u["VipLuck"].is_number() ? u["VipLuck"].get<double>() : 0.0;
			int clanId = SafeJsonInt(u, "ClanId", 0);
			std::string clanNom = SafeJsonStr(u, "ClanNombre", "");
			int clanNiv = SafeJsonInt(u, "ClanNivel", 0);
			if(clanId > 0 && !clanNom.empty())
				lobbyClanText = epro::format(L"{} (Nv. {})", BufferIO::DecodeUTF8(clanNom), clanNiv);
			else
				lobbyClanText = L"Sin Clan";
			lobbyMedalsGot = SafeJsonInt(u, "MedallasObtenidas", 0);
			lobbyMedalsTotal = SafeJsonInt(u, "MedallasTotales", 81);
		} else if(cardResp.contains("success") && cardResp["success"].is_boolean() && cardResp["success"].get<bool>()) {
			lobbyPlayerLevel = SafeJsonInt(cardResp, "nivel", playerLevel);
			lobbyPlayerAvatarFile = SafeJsonStr(cardResp, "avatarArchivo", "AVA-001.png");
			lobbyPlayerVipName = SafeJsonStr(cardResp, "vipNombre", "");
			lobbyPlayerDisplayName = curUser;
		} else {
			lobbyPlayerLevel = playerLevel;
			lobbyPlayerStarShips = playerStarShips;
			lobbyPlayerCristales = playerCristales;
			lobbyPlayerDisplayName = curUser;
		}
		if(profResp.contains("success") && profResp["success"].is_boolean() && profResp["success"].get<bool>()) {
			lobbyPlayerCristales = SafeJsonInt64(profResp, "cristales", lobbyPlayerCristales);
			lobbyPlayerStarShips = SafeJsonInt64(profResp, "starShips", lobbyPlayerStarShips);
			lobbyMailboxPending = SafeJsonInt(profResp, "buzonPendientes", 0);
			lobbyPlayerMedalTitle = SafeJsonStr(profResp, "medallaDestacadaTitulo", "");
			lobbyPlayerMedalFile = SafeJsonStr(profResp, "medallaDestacadaArchivo", "");
		}
		lobbyTop3.clear();
		if(rankResp.contains("success") && rankResp["success"].is_boolean() && rankResp["success"].get<bool>() && rankResp.contains("players") && rankResp["players"].is_array()) {
			for(const auto& p : rankResp["players"]) {
				if((int)lobbyTop3.size() >= 3) break;
				LobbyTopEntry te;
				te.pos = SafeJsonInt(p, "posicion", (int)lobbyTop3.size() + 1);
				te.nivel = SafeJsonInt(p, "nivel", 1);
				te.exp = SafeJsonInt64(p, "exp", 0);
				te.usuario = BufferIO::DecodeUTF8(SafeJsonStr(p, "usuario", ""));
				te.avatarArchivo = SafeJsonStr(p, "avatarArchivo", "AVA-001.png");
				lobbyTop3.push_back(std::move(te));
			}
		}
		if(puzResp.contains("success") && puzResp["success"].is_boolean() && puzResp["success"].get<bool>() && puzResp.contains("selected") && puzResp["selected"].is_object()) {
			const auto& sel = puzResp["selected"];
			std::wstring tit = BufferIO::DecodeUTF8(SafeJsonStr(sel, "Titulo", "Evento Mensual"));
			std::wstring est = BufferIO::DecodeUTF8(SafeJsonStr(sel, "EstadoActual", ""));
			if(tit.rfind(L"Rompecabezas ", 0) == 0) {
				tit = tit.substr(13);
			} else if(tit.rfind(L"Rompecabezas: ", 0) == 0) {
				tit = tit.substr(14);
			}
			int gotPieces = 0;
			if(puzResp.contains("pieces") && puzResp["pieces"].is_array()) {
				for(const auto& pc : puzResp["pieces"]) {
					if(SafeJsonInt(pc, "Cantidad", 0) > 0)
						gotPieces++;
				}
			}
			lobbyPuzzleText = epro::format(L"Rompecabezas: {} ({}) \u2014 {}/20 fichas", tit, est, gotPieces);
		} else {
			lobbyPuzzleText = L"Rompecabezas: Sin evento activo (del 1 al 28)";
		}
		lobbyStatsReady = true;
	}).detach();
}

void Game::ProcessPendingLobbyStats() {
	if(!lobbyStatsReady.exchange(false))
		return;
	int pingMs = 0, onC = 0;
	int pLvl = 1, pvpDuels = 0, npcDuels = 0, medalsGot = 0, medalsTot = 81, mailPend = 0;
	double expPct = 0.0, pvpWr = 0.0, npcWr = 0.0, bExp = 0.0, bSS = 0.0, bLuck = 0.0;
	double bAvaExp = 0.0, bAvaSS = 0.0, bAvaLuck = 0.0;
	double bClanExp = 0.0, bClanSS = 0.0, bClanLuck = 0.0;
	double bMedExp = 0.0, bMedSS = 0.0, bMedLuck = 0.0;
	double bVipExp = 0.0, bVipSS = 0.0, bVipLuck = 0.0;
	long long expIn = 0, expNext = 100, ss = 0, cd = 0;
	std::string avFile, vipName, medTitle, medFile;
	std::wstring pName, clanTxt, puzTxt, actTxt;
	std::vector<LobbyTopEntry> top3Copy;
	std::vector<LobbyLogEntry> logsCopy;
	{
		std::lock_guard<epro::mutex> lk(lobbyStatsMutex);
		pingMs = lobbyPingMs;
		onC = lobbyOnlineCuentas;
		pLvl = lobbyPlayerLevel;
		expPct = lobbyPlayerExpPct;
		expIn = lobbyPlayerExpInLevel;
		expNext = lobbyPlayerExpNext;
		ss = lobbyPlayerStarShips;
		cd = lobbyPlayerCristales;
		pvpDuels = lobbyPlayerPvpDuels;
		pvpWr = lobbyPlayerPvpWr;
		npcDuels = lobbyPlayerNpcDuels;
		npcWr = lobbyPlayerNpcWr;
		avFile = lobbyPlayerAvatarFile;
		vipName = lobbyPlayerVipName;
		medTitle = lobbyPlayerMedalTitle;
		medFile = lobbyPlayerMedalFile;
		pName = lobbyPlayerDisplayName;
		bExp = lobbyBonusExp;
		bSS = lobbyBonusSS;
		bLuck = lobbyBonusLuck;
		bAvaExp = lobbyBonusAvaExp;
		bAvaSS = lobbyBonusAvaSS;
		bAvaLuck = lobbyBonusAvaLuck;
		bClanExp = lobbyBonusClanExp;
		bClanSS = lobbyBonusClanSS;
		bClanLuck = lobbyBonusClanLuck;
		bMedExp = lobbyBonusMedExp;
		bMedSS = lobbyBonusMedSS;
		bMedLuck = lobbyBonusMedLuck;
		bVipExp = lobbyBonusVipExp;
		bVipSS = lobbyBonusVipSS;
		bVipLuck = lobbyBonusVipLuck;
		clanTxt = lobbyClanText;
		medalsGot = lobbyMedalsGot;
		medalsTot = lobbyMedalsTotal;
		mailPend = lobbyMailboxPending;
		puzTxt = lobbyPuzzleText;
		actTxt = lobbyLatestActivity;
		top3Copy = lobbyTop3;
		logsCopy = lobbyLogs;
	}
	playerLevel = pLvl;
	playerStarShips = ss;
	if(stLobbyPlayerName)
		stLobbyPlayerName->setText(pName.empty() ? L"Duelista" : pName.c_str());
	if(stLobbyPlayerLevel)
		stLobbyPlayerLevel->setText(epro::format(L"Nivel {}", pLvl).c_str());
	if(stLobbyExpText) {
		if(pLvl >= 300)
			stLobbyExpText->setText(L"EXP: M\u00C1XIMO (100%)");
		else
			stLobbyExpText->setText(epro::format(L"EXP: {} / {} ({:.1f}%)", expIn, expNext, expPct).c_str());
	}
	if(stLobbyPvpStats)
		stLobbyPvpStats->setText(epro::format(L"PvP: {:.1f}% WR  ({} duelos)", pvpWr, pvpDuels).c_str());
	if(stLobbyNpcStats)
		stLobbyNpcStats->setText(epro::format(L"NPC: {:.1f}% WR  ({} duelos)", npcWr, npcDuels).c_str());
	if(stLobbyStarShips)
		stLobbyStarShips->setText(epro::format(L"{} SS", FormatThousandsDots(ss)).c_str());
	if(stLobbyCristales)
		stLobbyCristales->setText(epro::format(L"{} CD", FormatThousandsDots(cd)).c_str());
	if(stTopNavSS)
		stTopNavSS->setText(epro::format(L"{} SS", FormatThousandsDots(ss)).c_str());
	if(stTopNavCD)
		stTopNavCD->setText(epro::format(L"{} CD", FormatThousandsDots(cd)).c_str());
	if(stLobbyMedallasCount)
		stLobbyMedallasCount->setText(epro::format(L"Medallas: {} / {}", medalsGot, medalsTot).c_str());
	if(stLobbyClanName)
		stLobbyClanName->setText(epro::format(L"Clan: {}", clanTxt).c_str());
	if(stLobbyAvatarPendingGift) {
		stLobbyAvatarPendingGift->setText(L"");
		stLobbyAvatarPendingGift->setVisible(false);
	}
	if(imgLobbyPendingGift)
		imgLobbyPendingGift->setVisible(false);
	if(imgLobbyAvatar && !avFile.empty()) {
		if(auto avTex = LoadAvatarTexture(avFile)) {
			imgLobbyAvatar->setImage(avTex);
			imgLobbyAvatar->setVisible(true);
		}
	}
	if(imgLobbyVip) {
		auto vipTex = LoadVipTexture(vipName);
		if(vipTex) {
			imgLobbyVip->setImage(vipTex);
			imgLobbyVip->setVisible(true);
		} else {
			imgLobbyVip->setVisible(false);
		}
	}
	if(imgLobbyMedal) {
		imgLobbyMedal->setVisible(false);
	}
	if(stLobbyMedalTitle) {
		stLobbyMedalTitle->setVisible(false);
	}
	if(stServerStatusLine)
		stServerStatusLine->setText(epro::format(L"\u25CF EN L\u00CDNEA   \u2022   {} ms   \u2022   {} conectados", pingMs, onC).c_str());
	if(stLobbyBonusVals[0]) stLobbyBonusVals[0]->setText(epro::format(L"Avatar: EXP +{:.1f}%   SS +{:.1f}%   Luck +{:.1f}%", bAvaExp, bAvaSS, bAvaLuck).c_str());
	if(stLobbyBonusVals[1]) stLobbyBonusVals[1]->setText(epro::format(L"Clan: EXP +{:.1f}%   SS +{:.1f}%   Luck +{:.1f}%", bClanExp, bClanSS, bClanLuck).c_str());
	if(stLobbyBonusVals[2]) stLobbyBonusVals[2]->setText(epro::format(L"Medallas: EXP +{:.1f}%   SS +{:.1f}%   Luck +{:.1f}%", bMedExp, bMedSS, bMedLuck).c_str());
	if(stLobbyBonusVals[3]) stLobbyBonusVals[3]->setText(epro::format(L"Vip: EXP +{:.1f}%   SS +{:.1f}%   Luck +{:.1f}%", bVipExp, bVipSS, bVipLuck).c_str());
	for(int ti = 0; ti < 3; ++ti) {
		if(ti < (int)top3Copy.size()) {
			const auto& e = top3Copy[ti];
			if(stTop3Line[ti])
				stTop3Line[ti]->setText(epro::format(L"#{}   {}   \u2022   Nv. {}   \u2022   {} EXP", e.pos, e.usuario, e.nivel, e.exp).c_str());
		} else {
			if(stTop3Line[ti]) stTop3Line[ti]->setText(L"");
		}
	}
	if(stLobbyPuzzleEvent)
		stLobbyPuzzleEvent->setText(puzTxt.c_str());
	for(int li = 0; li < 3; ++li) {
		if(li < (int)logsCopy.size()) {
			if(stLobbyLogText[li]) stLobbyLogText[li]->setText(logsCopy[li].text.c_str());
			if(stLobbyLogTime[li]) stLobbyLogTime[li]->setText(logsCopy[li].time.c_str());
		} else {
			if(stLobbyLogText[li]) stLobbyLogText[li]->setText(L"");
			if(stLobbyLogTime[li]) stLobbyLogTime[li]->setText(L"");
		}
	}
	if(stLobbyActivityText)
		stLobbyActivityText->setText(actTxt.c_str());
	ResizeMainMenuScreen();
}

static std::wstring s_pendingLoginNotice;

static std::string Xd(const uint8_t* d, size_t n, uint8_t k) {
	std::string o(n, '\0');
	for(size_t i = 0; i < n; ++i)
		o[i] = static_cast<char>(d[i] ^ static_cast<uint8_t>((k + i * 7) & 0xFF));
	return o;
}

#ifdef _WIN32
static std::string AniExeSha256Hex() {
	static std::string cached;
	if(!cached.empty()) return cached;
	wchar_t pathBuf[MAX_PATH] = {};
	if(!GetModuleFileNameW(nullptr, pathBuf, MAX_PATH)) return "";
	std::ifstream f(pathBuf, std::ios::binary);
	if(!f) return "";
	static const uint32_t K[64] = {
		0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
		0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
		0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
		0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
		0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
		0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
		0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
		0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
	};
	uint32_t H[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
	auto rotr = [](uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); };
	auto procBlock = [&](const uint8_t blk[64]) {
		uint32_t w[64];
		for(int i = 0; i < 16; ++i)
			w[i] = ((uint32_t)blk[i*4]<<24)|((uint32_t)blk[i*4+1]<<16)|((uint32_t)blk[i*4+2]<<8)|blk[i*4+3];
		for(int i = 16; i < 64; ++i) {
			uint32_t s0 = rotr(w[i-15],7)^rotr(w[i-15],18)^(w[i-15]>>3);
			uint32_t s1 = rotr(w[i-2],17)^rotr(w[i-2],19)^(w[i-2]>>10);
			w[i] = w[i-16] + s0 + w[i-7] + s1;
		}
		uint32_t a=H[0],b=H[1],c=H[2],d=H[3],e=H[4],fv=H[5],g=H[6],h=H[7];
		for(int i = 0; i < 64; ++i) {
			uint32_t S1 = rotr(e,6)^rotr(e,11)^rotr(e,25);
			uint32_t ch = (e&fv)^((~e)&g);
			uint32_t t1 = h + S1 + ch + K[i] + w[i];
			uint32_t S0 = rotr(a,2)^rotr(a,13)^rotr(a,22);
			uint32_t maj = (a&b)^(a&c)^(b&c);
			uint32_t t2 = S0 + maj;
			h=g; g=fv; fv=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
		}
		H[0]+=a; H[1]+=b; H[2]+=c; H[3]+=d; H[4]+=e; H[5]+=fv; H[6]+=g; H[7]+=h;
	};
	uint8_t buf[65536], blk[64];
	size_t blen = 0;
	uint64_t totalBits = 0;
	while(f) {
		f.read(reinterpret_cast<char*>(buf), sizeof(buf));
		std::streamsize n = f.gcount();
		if(n <= 0) break;
		totalBits += (uint64_t)n * 8ULL;
		size_t off = 0;
		while(off < (size_t)n) {
			size_t cp = std::min((size_t)64 - blen, (size_t)n - off);
			std::memcpy(blk + blen, buf + off, cp);
			blen += cp;
			off += cp;
			if(blen == 64) { procBlock(blk); blen = 0; }
		}
	}
	blk[blen++] = 0x80;
	if(blen > 56) {
		std::memset(blk + blen, 0, 64 - blen);
		procBlock(blk);
		blen = 0;
	}
	std::memset(blk + blen, 0, 56 - blen);
	for(int i = 0; i < 8; ++i) blk[56 + i] = (uint8_t)(totalBits >> (56 - i * 8));
	procBlock(blk);
	static const char hex[] = "0123456789abcdef";
	cached.reserve(64);
	for(int i = 0; i < 8; ++i) {
		for(int j = 7; j >= 0; --j) cached.push_back(hex[(H[i] >> (j * 4)) & 0xF]);
	}
	return cached;
}
#endif

void Game::SubmitLogin() {
	if(!ebLoginUser || !ebLoginPass || !btnLoginSubmit || !stLoginStatus)
		return;
	std::string loginStr = BufferIO::EncodeUTF8(ebLoginUser->getText());
	std::string passStr = BufferIO::EncodeUTF8(ebLoginPass->getText());
	if(loginStr.empty() || passStr.empty()) {
		stLoginStatus->setOverrideColor(irr::video::SColor(255, 255, 100, 100));
		stLoginStatus->setText(L"Ingresa tu usuario/correo y contrasena.");
		return;
	}
	btnLoginSubmit->setEnabled(false);
	stLoginStatus->setOverrideColor(irr::video::SColor(255, 255, 220, 120));
	stLoginStatus->setText(L"Verificando credenciales...");

	std::string caPath = gGameConfig ? gGameConfig->ssl_certificate_path : "";
#if EDOPRO_ANDROID
	std::string plataforma = "android";
#else
	std::string plataforma = "pc";
#endif

	epro::thread([this, loginStr, passStr, plataforma, caPath]() {
		nlohmann::json bodyJson = {
			{ "login", loginStr },
			{ "password", passStr },
			{ "plataforma", plataforma }, { "clientVersion", "1.0.12" }
		};
#ifdef _WIN32
		std::string eh = AniExeSha256Hex();
		if(!eh.empty()) bodyJson["eh"] = eh;
#endif
		std::string payload = bodyJson.dump();
		std::vector<std::string> endpoints;
		auto hosts = GetCandidateApiHosts();
		for(const auto& h : hosts) {
			endpoints.push_back(h + "/api/auth/login");
		}

		bool ok = false;
		std::wstring userW;
		std::wstring noticeW;
		std::string tokenStr;
		std::wstring errW = L"No se pudo conectar con el servidor.";
		long long stagingSS = 0;
		long long stagingCD = 0;
		int stagingLvl = 1, stagingExp = 1;

		for(const auto& url : endpoints) {
			auto curl = curl_easy_init();
			if(!curl) continue;
			struct curl_slist* headers = nullptr;
			headers = curl_slist_append(headers, "Content-Type: application/json");
			std::string resp;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
			curl_easy_setopt(curl, CURLOPT_POST, 1L);
			curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
			curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 2L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 4L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			CURLcode res = curl_easy_perform(curl);
			long httpCode = 0;
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
			curl_slist_free_all(headers);
			curl_easy_cleanup(curl);

			if(res == CURLE_OK && !resp.empty()) {
				auto j = nlohmann::json::parse(resp, nullptr, false);
				if(!j.is_discarded() && j.is_object()) {
					if(j.value("success", false) && j.contains("user") && j["user"].is_object()) {
						ok = true;
						userW = BufferIO::DecodeUTF8(j["user"].value("usuario", ""));
						tokenStr = j.value("token", "");
						if(j.contains("securityNotice") && j["securityNotice"].is_string()) {
							std::string sn = j["securityNotice"].get<std::string>();
							if(!sn.empty()) noticeW = BufferIO::DecodeUTF8(sn);
						}
						stagingSS = SafeJsonInt64(j["user"], "starShips", 0);
						stagingCD = SafeJsonInt64(j["user"], "cristales", 0);
						stagingLvl = SafeJsonInt(j["user"], "nivel", 1);
						stagingExp = SafeJsonInt(j["user"], "exp", 1);
						size_t pos = url.find("/api/auth/login");
						if(pos != std::string::npos) {
							OnApiHostSucceeded(url.substr(0, pos));
						}
						break;
					} else {
						std::string e = j.value("error", "Usuario o contrasena incorrectos.");
						errW = BufferIO::DecodeUTF8(e);
						if(httpCode >= 400 && httpCode < 500)
							break;
					}
				}
			}
		}

		// Inventory & decks preload asynchronously after entering Lobby so login completes in milliseconds
		std::unordered_map<uint32_t, int> stagingCards;
		std::unordered_map<uint32_t, int> stagingOrder;
		std::unordered_map<uint32_t, long long> stagingPrices;
		std::vector<UserDeckSlot> stagingDecks;
		bool hasInv = false;

		{
			std::lock_guard<epro::mutex> lk(loginResultMutex);
			loginPendingSuccess = ok;
			s_pendingLoginNotice = std::move(noticeW);
			loginPendingUser = std::move(userW);
			loginPendingToken = std::move(tokenStr);
			loginPendingError = std::move(errW);
			loginPendingHasInventory = hasInv;
			loginPendingPlayerStarShips = stagingSS;
			loginPendingPlayerCristales = stagingCD;
			loginPendingPlayerLevel = stagingLvl;
			loginPendingPlayerExp = stagingExp;
			loginPendingCardInventory = std::move(stagingCards);
			loginPendingCardInventoryOrder = std::move(stagingOrder);
			loginPendingCardSellPrices = std::move(stagingPrices);
			loginPendingUserDeckSlots = std::move(stagingDecks);
		}
		loginResultReady = true;
	}).detach();
}

void Game::ProcessPendingLoginResult() {
	if(!loginResultReady.exchange(false))
		return;
	bool ok = false;
	std::wstring userW;
	std::string tokenStr;
	std::wstring errW;
	bool hasInv = false;
	long long ss = 0;
	long long cdVal = 0;
	int lvl = 1, exp = 1;
	std::unordered_map<uint32_t, int> cInv;
	std::unordered_map<uint32_t, int> cOrder;
	std::unordered_map<uint32_t, long long> cPrices;
	std::vector<UserDeckSlot> dSlots;
	std::wstring loginNoticeW;
	{
		std::lock_guard<epro::mutex> lk(loginResultMutex);
		ok = loginPendingSuccess;
		loginNoticeW = std::move(s_pendingLoginNotice);
		s_pendingLoginNotice.clear();
		userW = loginPendingUser;
		tokenStr = loginPendingToken;
		errW = loginPendingError;
		hasInv = loginPendingHasInventory;
		ss = loginPendingPlayerStarShips;
		cdVal = loginPendingPlayerCristales;
		lvl = loginPendingPlayerLevel;
		exp = loginPendingPlayerExp;
		cInv = std::move(loginPendingCardInventory);
		cOrder = std::move(loginPendingCardInventoryOrder);
		cPrices = std::move(loginPendingCardSellPrices);
		dSlots = std::move(loginPendingUserDeckSlots);
	}
	if(btnLoginSubmit)
		btnLoginSubmit->setEnabled(true);
	if(ok && !userW.empty()) {
		isLoggedIn = true;
		loggedInUser = userW;
		sessionToken = tokenStr;
		{
			std::lock_guard<epro::mutex> lk(inventoryMutex);
			playerStarShips = ss;
			playerCristales = cdVal;
			playerLevel = lvl;
			playerExp = exp;
			if(hasInv) {
				cardInventory = std::move(cInv);
				cardInventoryOrder = std::move(cOrder);
				cardSellPrices = std::move(cPrices);
				userDeckSlots = std::move(dSlots);
			}
		}
		if(ebNickName) {
			ebNickName->setText(loggedInUser.c_str());
			ebNickName->setEnabled(false);
		}
		if(ebNickNameOnline) {
			ebNickNameOnline->setText(loggedInUser.c_str());
			ebNickNameOnline->setEnabled(false);
		}
		if(gGameConfig)
			gGameConfig->nickname = loggedInUser;
		if(ebLoginPass)
			ebLoginPass->setText(L"");
		if(wLogin)
			wLogin->setVisible(false);
		if(wBtnSettings)
			if(!wMainMenu || !wMainMenu->isVisible()) {
			wBtnSettings->setVisible(false);
		}
		if(wMainMenu) {
			ResizeMainMenuScreen();
			lobbyPlayerStarShips = ss;
			lobbyPlayerCristales = cdVal;
			lobbyPlayerLevel = lvl;
			lobbyPlayerDisplayName = loggedInUser;
			if(stTopNavSS)
				stTopNavSS->setText(epro::format(L"{} SS", FormatThousandsDots(ss)).c_str());
			if(stTopNavCD)
				stTopNavCD->setText(epro::format(L"{} CD", FormatThousandsDots(cdVal)).c_str());
			if(stLobbyPlayerName)
				stLobbyPlayerName->setText(loggedInUser.empty() ? L"Duelista" : loggedInUser.c_str());
			if(stLobbyPlayerLevel)
				stLobbyPlayerLevel->setText(epro::format(L"Nivel {}", playerLevel).c_str());
			FetchLobbyStatsAsync();
			if(!loginNoticeW.empty())
				PopupMessage(loginNoticeW);
			std::thread([this]() { FetchUserInventoryAndDecks(); }).detach();
			wMainMenu->setVisible(true);
			env->getRootGUIElement()->bringToFront(wMainMenu);
			ShowTopNavBar(true);
			if(wBtnSettings) wBtnSettings->setVisible(false);
			env->setFocus(wMainMenu);
		}
	} else if(stLoginStatus) {
		stLoginStatus->setOverrideColor(irr::video::SColor(255, 255, 100, 100));
		stLoginStatus->setText(errW.c_str());
	}
}

static nlohmann::json CallSessionApi(const std::string& endpoint, const std::string& token, const std::string& postJson) {
	if(token.empty()) return {};
	auto curl_handle = curl_easy_init();
	if(!curl_handle) return {};
	auto hosts = GetCandidateApiHosts();
	struct curl_slist* headers = nullptr;
	std::string authHeader = "Authorization: Bearer " + token;
	headers = curl_slist_append(headers, authHeader.c_str());
	if(!postJson.empty())
		headers = curl_slist_append(headers, "Content-Type: application/json");
	std::string resp;
	for(const auto& host : hosts) {
		std::string url = host + endpoint;
		curl_easy_setopt(curl_handle, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, headers);
		curl_easy_setopt(curl_handle, CURLOPT_CONNECTTIMEOUT, 4L);
		curl_easy_setopt(curl_handle, CURLOPT_TIMEOUT, 15L);
		curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 0L);
		curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYHOST, 0L);
		curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
		curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, &resp);
		curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
		curl_easy_setopt(curl_handle, CURLOPT_NOPROXY, "*");
		curl_easy_setopt(curl_handle, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
		curl_easy_setopt(curl_handle, CURLOPT_ACCEPT_ENCODING, "");
		curl_easy_setopt(curl_handle, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(curl_handle, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
		curl_easy_setopt(curl_handle, CURLOPT_TCP_NODELAY, 1L);
		if(!postJson.empty()) {
			curl_easy_setopt(curl_handle, CURLOPT_POST, 1L);
			curl_easy_setopt(curl_handle, CURLOPT_POSTFIELDS, postJson.c_str());
			curl_easy_setopt(curl_handle, CURLOPT_POSTFIELDSIZE, (long)postJson.size());
		} else {
			curl_easy_setopt(curl_handle, CURLOPT_HTTPGET, 1L);
		}
		resp.clear();
		auto res = curl_easy_perform(curl_handle);
		if(res == CURLE_OK && !resp.empty()) {
			try {
				auto j = nlohmann::json::parse(resp);
				OnApiHostSucceeded(host);
				curl_slist_free_all(headers);
				curl_easy_cleanup(curl_handle);
				return j;
			} catch(...) {}
		}
	}
	curl_slist_free_all(headers);
	curl_easy_cleanup(curl_handle);
	return {};
}

void Game::FetchUserInventoryAndDecks() {
	if(!isLoggedIn || sessionToken.empty()) return;
	auto invJson = CallSessionApi("/api/user/inventory?compact=1", sessionToken);
	if(invJson.contains("success") && invJson["success"].is_boolean() && invJson["success"].get<bool>()) {
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		if(invJson.contains("profile") && invJson["profile"].is_object()) {
			const auto& prof = invJson["profile"];
			playerLevel = SafeJsonInt(prof, "nivel", 1);
			playerExp = SafeJsonInt(prof, "exp", 1);
			if(prof.contains("starShips") && prof["starShips"].is_number())
				playerStarShips = prof["starShips"].get<long long>();
		}
		cardInventory.clear();
		cardInventoryOrder.clear();
		cardSellPrices.clear();
		if(invJson.contains("cards") && invJson["cards"].is_array()) {
			int invIdx = 0;
			for(const auto& c : invJson["cards"]) {
				uint32_t code = static_cast<uint32_t>(SafeJsonInt(c, "passcode", 0));
				int qty = SafeJsonInt(c, "cantidad", 0);
				long long sellPrice = 0;
				if(c.contains("precioRecompra") && c["precioRecompra"].is_number())
					sellPrice = c["precioRecompra"].get<long long>();
				if(code > 0 && qty > 0) {
					cardInventory[code] = qty;
					cardInventoryOrder[code] = invIdx++;
					cardSellPrices[code] = sellPrice;
				}
			}
		}
	}
	auto decksJson = CallSessionApi("/api/user/decks", sessionToken);
	if(decksJson.contains("success") && decksJson["success"].is_boolean() && decksJson["success"].get<bool>()) {
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		userDeckSlots.clear();
		std::string srvActiveName = SafeJsonStr(decksJson, "activeDeckName", "");
		if(decksJson.contains("decks") && decksJson["decks"].is_array()) {
			for(const auto& d : decksJson["decks"]) {
				UserDeckSlot slotObj;
				slotObj.slot = SafeJsonInt(d, "slot", 1);
				slotObj.name = BufferIO::DecodeUTF8(SafeJsonStr(d, "nombreDeck", "Deck"));
				if(srvActiveName.empty() && d.contains("esActivo") && d["esActivo"].is_boolean() && d["esActivo"].get<bool>())
					srvActiveName = SafeJsonStr(d, "nombreDeck", "");
				auto loadVec = [](const nlohmann::json& arr, Deck::Vector& out) {
					if(!arr.is_array()) return;
					for(const auto& item : arr) {
						if(item.is_number()) {
							uint32_t code = item.get<uint32_t>();
							if(auto* cd = gDataManager->GetCardData(code))
								out.push_back(cd);
						}
					}
				};
				if(d.contains("main")) loadVec(d["main"], slotObj.deck.main);
				if(d.contains("extra")) loadVec(d["extra"], slotObj.deck.extra);
				if(d.contains("side")) loadVec(d["side"], slotObj.deck.side);
				userDeckSlots.push_back(std::move(slotObj));
			}
		}
		if(!srvActiveName.empty()) {
			activeUserDeckName = BufferIO::DecodeUTF8(srvActiveName);
			gGameConfig->lastdeck = activeUserDeckName;
		}
	}
}

bool Game::SetActiveUserDeckOnServer(int slot, std::wstring& errOut) {
	if(!isLoggedIn || sessionToken.empty()) {
		errOut = L"Debes iniciar sesi\u00F3n para fijar el deck activo.";
		return false;
	}
	nlohmann::json body;
	body["slot"] = slot;
	auto resp = CallSessionApi("/api/user/decks/set-active", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		std::string nm = SafeJsonStr(resp, "nombreDeck", "");
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		if(!nm.empty()) {
			activeUserDeckName = BufferIO::DecodeUTF8(nm);
			gGameConfig->lastdeck = activeUserDeckName;
		}
		return true;
	}
	errOut = BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "Guarda el deck en este slot antes de dejarlo activo."));
	return false;
}

bool Game::SaveUserDeckToServer(int slot, const std::wstring& name, const Deck& deck, std::wstring& errOut) {
	if(!isLoggedIn || sessionToken.empty()) {
		errOut = L"Debes iniciar sesión para guardar el deck.";
		return false;
	}
	nlohmann::json body;
	body["slot"] = slot;
	body["nombreDeck"] = BufferIO::EncodeUTF8(name);
	nlohmann::json mainArr = nlohmann::json::array();
	nlohmann::json extraArr = nlohmann::json::array();
	nlohmann::json sideArr = nlohmann::json::array();
	for(const auto* c : deck.main) if(c) mainArr.push_back(c->code);
	for(const auto* c : deck.extra) if(c) extraArr.push_back(c->code);
	for(const auto* c : deck.side) if(c) sideArr.push_back(c->code);
	body["main"] = mainArr;
	body["extra"] = extraArr;
	body["side"] = sideArr;
	auto resp = CallSessionApi("/api/user/decks/save", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		bool found = false;
		for(auto& s : userDeckSlots) {
			if(s.slot == slot) {
				s.name = name;
				s.deck = deck;
				found = true;
				break;
			}
		}
		if(!found) {
			UserDeckSlot s;
			s.slot = slot;
			s.name = name;
			s.deck = deck;
			userDeckSlots.push_back(std::move(s));
		}
		return true;
	}
	errOut = BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "Error al guardar el deck en el servidor."));
	return false;
}

bool Game::SellCardFromInventory(uint32_t passcode, int qty, std::wstring& msgOut) {
	if(!isLoggedIn || sessionToken.empty()) {
		msgOut = L"Debes iniciar sesión.";
		return false;
	}
	nlohmann::json body;
	body["passcode"] = passcode;
	body["cantidad"] = qty;
	auto resp = CallSessionApi("/api/user/inventory/sell", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		int newQty = SafeJsonInt(resp, "nuevaCantidad", 0);
		long long gained = resp.contains("starShipsGanados") && resp["starShipsGanados"].is_number() ? resp["starShipsGanados"].get<long long>() : 0;
		long long totalSS = resp.contains("starShipsTotales") && resp["starShipsTotales"].is_number() ? resp["starShipsTotales"].get<long long>() : playerStarShips;
		{
			std::lock_guard<epro::mutex> lk(inventoryMutex);
			if(newQty > 0) cardInventory[passcode] = newQty;
			else cardInventory.erase(passcode);
			playerStarShips = totalSS;
		}
		msgOut = epro::format(L"Vendida(s) {}x (+{} StarShips)", qty, gained);
		return true;
	}
	msgOut = BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo vender la carta."));
	return false;
}

bool Game::ValidateNpcChallengeOnServer(int npcId, bool isLeyenda, std::wstring& errOut) {
	if(!isLoggedIn || sessionToken.empty()) return true;
	nlohmann::json body;
	body["npcId"] = npcId;
	body["modalidad"] = isLeyenda ? "NPC_LEYENDA" : "NPC_NORMAL";
	auto resp = CallSessionApi("/api/adventure/challenge", sessionToken, body.dump());
	if(resp.contains("allowed") && resp["allowed"].is_boolean()) {
		if(resp["allowed"].get<bool>()) return true;
		errOut = BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "Nivel insuficiente para retar a este NPC."));
		return false;
	}
	return true;
}

void Game::StartDuelSessionOnServer(bool isAdventure, int npcId, const std::string& opponentName) {
	if(!isLoggedIn || sessionToken.empty() || dInfo.player_type >= 7 || dInfo.isReplay) return;
	nlohmann::json body;
	bool isLeyenda = isAdventure && cbAdventureDifficulty && cbAdventureDifficulty->getSelected() == 1;
	body["modalidad"] = isAdventure ? (isLeyenda ? "NPC_LEYENDA" : "NPC_NORMAL") : "ONLINE";
	body["tipoDuelo"] = isAdventure ? "RANKED" : (currentRoomIsSinLimite ? "SIN_LIMITE" : (currentRoomIsRanked ? "RANKED" : "AMISTOSO"));
	body["oponenteRef"] = isAdventure ? std::to_string(npcId) : (opponentName.empty() ? "Jugador" : opponentName);
	auto resp = CallSessionApi("/api/duel/start", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		long long sid = resp.contains("duelSessionId") && resp["duelSessionId"].is_number() ? resp["duelSessionId"].get<long long>() : 0;
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		activeDuelSessionId = sid;
	}
}

void Game::NotifyDuelResultToServer(bool isAdventure, int npcId, const std::string& opponentName, bool isWin, int turnos, const std::string& tipoFin) {
	if(!isLoggedIn || sessionToken.empty() || dInfo.player_type >= 7 || dInfo.isReplay) return;
	long long sid = 0;
	{
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		sid = activeDuelSessionId;
		activeDuelSessionId = 0;
	}
	nlohmann::json body;
	bool isLeyenda = isAdventure && cbAdventureDifficulty && cbAdventureDifficulty->getSelected() == 1;
	body["duelSessionId"] = sid;
	body["modalidad"] = isAdventure ? (isLeyenda ? "NPC_LEYENDA" : "NPC_NORMAL") : "ONLINE";
	body["tipoDuelo"] = isAdventure ? "RANKED" : (currentRoomIsSinLimite ? "SIN_LIMITE" : (currentRoomIsRanked ? "RANKED" : "AMISTOSO"));
	body["oponenteRef"] = isAdventure ? std::to_string(npcId) : (opponentName.empty() ? "Jugador" : opponentName);
	body["resultado"] = isWin ? "WIN" : "LOSS";
	body["turnos"] = turnos;
	body["tipoFin"] = tipoFin;
	auto resp = CallSessionApi("/api/duel/finish", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		uint32_t cardCode = static_cast<uint32_t>(SafeJsonInt(resp, "cartaGanadaPasscode", 0));
		std::string cardName = SafeJsonStr(resp, "cartaGanadaNombre", "");
		std::string cardRareza = SafeJsonStr(resp, "cartaGanadaRareza", "Comun");
		std::string medalTitle = SafeJsonStr(resp, "medallaGanadaTitulo", "");
		std::string medalFile = SafeJsonStr(resp, "medallaGanadaArchivo", "");
		long long ssGained = resp.contains("starShipsGanados") && resp["starShipsGanados"].is_number() ? resp["starShipsGanados"].get<long long>() : 0;
		int expGained = SafeJsonInt(resp, "expGanada", 0);
		int expTotal = SafeJsonInt(resp, "expTotal", playerExp);
		int newLevel = SafeJsonInt(resp, "nivelNuevo", playerLevel);
		bool leveledUp = resp.contains("subioDeNivel") && resp["subioDeNivel"].is_boolean() && resp["subioDeNivel"].get<bool>();
		std::string statusMsg = SafeJsonStr(resp, "mensajeEstado", "");
		{
			std::lock_guard<epro::mutex> lk(inventoryMutex);
			if(cardCode > 0) cardInventory[cardCode] = cardInventory[cardCode] + 1;
			if(resp.contains("starShipsTotales") && resp["starShipsTotales"].is_number())
				playerStarShips = resp["starShipsTotales"].get<long long>();
			playerExp = expTotal;
			playerLevel = newLevel;
		}
		{
			std::lock_guard<epro::mutex> glk(gMutex);
			pendingDuelReward = DuelRewardData{};
			pendingDuelReward.valid = true;
			pendingDuelReward.isWin = isWin;
			pendingDuelReward.expBase = SafeJsonInt(resp, "expBaseGanada", 0);
			pendingDuelReward.ssBase = SafeJsonInt(resp, "ssBaseGanado", 0);
			pendingDuelReward.expTotalGained = expGained;
			pendingDuelReward.ssTotalGained = ssGained;
			pendingDuelReward.ssFirstWin = SafeJsonInt(resp, "starShipsPrimeraVictoria", 0);
			pendingDuelReward.avaExpPct = resp.contains("avaExpPct") && resp["avaExpPct"].is_number() ? resp["avaExpPct"].get<double>() : 0.0;
			pendingDuelReward.avaSSPct = resp.contains("avaSSPct") && resp["avaSSPct"].is_number() ? resp["avaSSPct"].get<double>() : 0.0;
			pendingDuelReward.medExpPct = resp.contains("medExpPct") && resp["medExpPct"].is_number() ? resp["medExpPct"].get<double>() : 0.0;
			pendingDuelReward.medSSPct = resp.contains("medSSPct") && resp["medSSPct"].is_number() ? resp["medSSPct"].get<double>() : 0.0;
			pendingDuelReward.clanExpPct = resp.contains("clanExpPct") && resp["clanExpPct"].is_number() ? resp["clanExpPct"].get<double>() : 0.0;
			pendingDuelReward.clanSSPct = resp.contains("clanSSPct") && resp["clanSSPct"].is_number() ? resp["clanSSPct"].get<double>() : 0.0;
			pendingDuelReward.clanName = SafeJsonStr(resp, "clanNombre", "");
			pendingDuelReward.vipExpPct = resp.contains("vipExpPct") && resp["vipExpPct"].is_number() ? resp["vipExpPct"].get<double>() : 0.0;
			pendingDuelReward.vipSSPct = resp.contains("vipSSPct") && resp["vipSSPct"].is_number() ? resp["vipSSPct"].get<double>() : 0.0;
			pendingDuelReward.vipName = SafeJsonStr(resp, "vipNombre", "");
			pendingDuelReward.totalLuckPct = resp.contains("totalLuckPct") && resp["totalLuckPct"].is_number() ? resp["totalLuckPct"].get<double>() : 0.0;
			pendingDuelReward.newLevel = newLevel;
			pendingDuelReward.leveledUp = leveledUp;
			pendingDuelReward.cardCode = cardCode;
			pendingDuelReward.cardName = cardName;
			pendingDuelReward.cardRareza = cardRareza;
			pendingDuelReward.extraCardsLines.clear();
			pendingDuelReward.extraCardCodes.clear();
			pendingDuelReward.extraCardNames.clear();
			pendingDuelReward.extraCardRarezas.clear();
			if(resp.contains("extraCards") && resp["extraCards"].is_array()) {
				for(const auto& ec : resp["extraCards"]) {
					std::string enom = SafeJsonStr(ec, "nombre", "");
					std::string erar = SafeJsonStr(ec, "rareza", "Comun");
					if(!enom.empty()) {
						pendingDuelReward.extraCardsLines.push_back("[" + erar + "] " + enom);
						pendingDuelReward.extraCardCodes.push_back((uint32_t)SafeJsonInt(ec, "passcode", 0));
						pendingDuelReward.extraCardNames.push_back(enom);
						pendingDuelReward.extraCardRarezas.push_back(erar);
					}
				}
			}
			pendingDuelReward.orbDropped = resp.contains("orbDropped") && resp["orbDropped"].is_boolean() && resp["orbDropped"].get<bool>();
			pendingDuelReward.orbAtributo = SafeJsonStr(resp, "orbAtributo", "");
			pendingDuelReward.orbCantidad = SafeJsonInt(resp, "orbCantidad", 0);
			pendingDuelReward.pvpDelta = SafeJsonInt(resp, "puntosPvPDelta", 0);
			pendingDuelReward.pvpTotal = SafeJsonInt(resp, "puntosPvPTotales", 1000);
			pendingDuelReward.pvpRango = SafeJsonStr(resp, "rangoPvP", "Bronce");
			pendingDuelReward.puzzleActive = resp.contains("puzzleEventActive") && resp["puzzleEventActive"].is_boolean() && resp["puzzleEventActive"].get<bool>();
			pendingDuelReward.puzzleDropped = resp.contains("puzzleDropped") && resp["puzzleDropped"].is_boolean() && resp["puzzleDropped"].get<bool>();
			pendingDuelReward.puzzlePiece = SafeJsonInt(resp, "puzzlePieceNumber", 0);
			pendingDuelReward.puzzleTitle = SafeJsonStr(resp, "puzzleEventTitle", "");
			pendingDuelReward.puzzleCarpeta = SafeJsonStr(resp, "puzzleCarpeta", "");
			pendingDuelReward.medalTitle = medalTitle;
			pendingDuelReward.medalFile = medalFile;
			pendingDuelReward.statusMsg = statusMsg;
			pendingDuelReward.hasTrivia = false;
			pendingDuelReward.triviaCards.clear();
			if(resp.contains("triviaChallenge") && resp["triviaChallenge"].is_object()) {
				const auto& tc = resp["triviaChallenge"];
				std::string tTok = SafeJsonStr(tc, "token", "");
				std::string tPreg = SafeJsonStr(tc, "pregunta", "");
				if(!tTok.empty() && !tPreg.empty() && tc.contains("cards") && tc["cards"].is_array() && tc["cards"].size() == 4) {
					pendingDuelReward.hasTrivia = true;
					pendingDuelReward.triviaToken = tTok;
					pendingDuelReward.triviaPregunta = tPreg;
					pendingDuelReward.triviaWaitSec = SafeJsonInt(tc, "waitSec", 5);
					pendingDuelReward.triviaAnswerSec = SafeJsonInt(tc, "answerSec", 10);
					pendingDuelReward.triviaIntento = SafeJsonInt(tc, "intento", 1);
					for(const auto& c : tc["cards"]) {
						pendingDuelReward.triviaCards.push_back((uint32_t)(c.is_number() ? c.get<int>() : 0));
					}
				}
			}
		}
	} else {
		std::lock_guard<epro::mutex> glk(gMutex);
		pendingDuelReward = DuelRewardData{};
		pendingDuelReward.valid = true;
		pendingDuelReward.isWin = isWin;
		pendingDuelReward.statusMsg = SafeJsonStr(resp, "error", "Duelo finalizado.");
	}
}

void Game::UpdateHostPrepPlayerSlot(int pos, const std::wstring& playerName) {
	if(pos < 0 || pos >= 6) return;
	if(playerName.empty()) {
		hostPrepTexturePending[pos].store(false);
		hostPrepPendingAvatarFile[pos].clear();
		hostPrepPendingFlagUrl[pos].clear();
		hostPrepPendingVipName[pos].clear();
		if(stHostPrepDuelist[pos]) stHostPrepDuelist[pos]->setText(L"");
		if(stHostPrepName[pos]) { stHostPrepName[pos]->setText(L""); stHostPrepName[pos]->setVisible(false); }
		if(imgHostPrepVip[pos]) imgHostPrepVip[pos]->setVisible(false);
		if(imgHostPrepAvatar[pos]) imgHostPrepAvatar[pos]->setVisible(false);
		if(imgHostPrepFlag[pos]) imgHostPrepFlag[pos]->setVisible(false);
		return;
	}
	auto it = playerCardCache.find(playerName);
	if(it == playerCardCache.end()) {
		PlayerCardCacheEntry entry;
		std::string utf8Name = BufferIO::EncodeUTF8(playerName);
		std::string escName;
		for(unsigned char c : utf8Name) {
			if(isalnum(c) || c == '_' || c == '-' || c == '.') escName.push_back((char)c);
			else {
				char buf[4];
				snprintf(buf, sizeof(buf), "%%%02X", c);
				escName += buf;
			}
		}
		auto resp = FetchAdventureApi("/api/public/player-card?usuario=" + escName);
		if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
			entry.level = SafeJsonInt(resp, "nivel", 1);
			entry.avatarFile = SafeJsonStr(resp, "avatarArchivo", "AVA-001.png");
			entry.clanNombre = SafeJsonStr(resp, "clanNombre", "Sin Clan");
			entry.clanNivel = SafeJsonInt(resp, "clanNivel", 0);
			entry.vipNombre = SafeJsonStr(resp, "vipNombre", "");
			entry.flagUrl = SafeJsonStr(resp, "flagUrl", "");
			if(resp.contains("winratePvp") && resp["winratePvp"].is_number())
				entry.winratePvp = resp["winratePvp"].get<double>();
		}
		it = playerCardCache.emplace(playerName, std::move(entry)).first;
	}
	if(stHostPrepName[pos]) {
		stHostPrepName[pos]->setText(playerName.c_str());
		stHostPrepName[pos]->setVisible(true);
	}
	if(stHostPrepDuelist[pos]) {
		std::wstring clanW = BufferIO::DecodeUTF8(it->second.clanNombre.empty() ? "Sin Clan" : it->second.clanNombre);
		std::wstring clanTxt = (it->second.clanNivel > 0)
			? epro::format(L"{} (Nv. {})", clanW, it->second.clanNivel)
			: clanW;
		std::wstring vipTxt = !it->second.vipNombre.empty()
			? BufferIO::DecodeUTF8(it->second.vipNombre)
			: L"Sin pase activo";
		stHostPrepDuelist[pos]->setText(epro::format(
			L"\n\nNivel: {}  |  PvP WR: {:.1f}%\nClan: {}\nVIP: {}",
			it->second.level, it->second.winratePvp, clanTxt, vipTxt
		).c_str());
	}
	// Defer OpenGL/Irrlicht texture loading to main render thread (critical on Android EGL)
	hostPrepPendingAvatarFile[pos] = it->second.avatarFile;
	hostPrepPendingFlagUrl[pos] = it->second.flagUrl;
	hostPrepPendingVipName[pos] = it->second.vipNombre;
	hostPrepTexturePending[pos].store(true);
}

irr::video::ITexture* Game::LoadVipTexture(const std::string& vipNombre) {
	if(vipNombre.empty() || !driver) return nullptr;
	std::string lowerVn = vipNombre;
	for(char& ch : lowerVn) ch = (char)tolower((unsigned char)ch);
	std::string fname;
	if(lowerVn.find("platino") != std::string::npos)
		fname = "vip_platino.png";
	else if(lowerVn.find("oro") != std::string::npos || lowerVn.find("dorad") != std::string::npos)
		fname = "vip_oro.png";
	else if(lowerVn.find("plata") != std::string::npos)
		fname = "vip_plata.png";
	else if(lowerVn.find("bronce") != std::string::npos)
		fname = "vip_bronce.png";
	else
		return nullptr;
	std::string localRel = "textures/vip/" + fname;
	bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
	auto* tex = driver->getTexture(localRel.c_str());
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	return tex;
}

void Game::ProcessPendingHostPrepTextures() {
	for(int pos = 0; pos < 6; ++pos) {
		if(!hostPrepTexturePending[pos].exchange(false))
			continue;
		if(imgHostPrepAvatar[pos]) {
			auto tex = LoadAvatarTexture(hostPrepPendingAvatarFile[pos]);
			if(tex) {
				imgHostPrepAvatar[pos]->setImage(tex);
				imgHostPrepAvatar[pos]->setVisible(true);
			} else {
				imgHostPrepAvatar[pos]->setVisible(false);
			}
		}
		if(imgHostPrepFlag[pos]) {
			auto fTex = LoadFlagTexture(hostPrepPendingFlagUrl[pos]);
			if(fTex) {
				imgHostPrepFlag[pos]->setImage(fTex);
				imgHostPrepFlag[pos]->setVisible(true);
			} else {
				imgHostPrepFlag[pos]->setVisible(false);
			}
		}
		if(imgHostPrepVip[pos]) {
			imgHostPrepVip[pos]->setVisible(false);
		}
	}
}

irr::video::ITexture* Game::LoadFlagTexture(const std::string& flagUrl) {
	if(flagUrl.empty() || !driver) return nullptr;
	auto slash = flagUrl.find_last_of('/');
	std::string fname = (slash != std::string::npos) ? flagUrl.substr(slash + 1) : flagUrl;
	if(fname.empty()) return nullptr;
	std::string localRel = "textures/flags/" + fname;
	auto tex = driver->getTexture(localRel.c_str());
	if(tex) return tex;

	Utils::MakeDirectory(EPRO_TEXT("textures"));
	Utils::MakeDirectory(EPRO_TEXT("textures/flags"));
	auto curl = curl_easy_init();
	if(curl) {
		std::string bytes;
		curl_easy_setopt(curl, CURLOPT_URL, flagUrl.c_str());
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 6L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
		curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
		long code = 0;
		auto res = curl_easy_perform(curl);
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
		curl_easy_cleanup(curl);
		if(res == CURLE_OK && code == 200 && !bytes.empty()) {
			std::ofstream out(localRel, std::ios::binary);
			if(out) {
				out.write(bytes.data(), bytes.size());
				out.close();
				tex = driver->getTexture(localRel.c_str());
			}
			if(!tex && device && device->getFileSystem()) {
				auto* memFile = device->getFileSystem()->createMemoryReadFile(
					const_cast<char*>(bytes.data()), static_cast<irr::s32>(bytes.size()), localRel.c_str(), false);
				if(memFile) {
					tex = driver->getTexture(memFile);
					memFile->drop();
				}
			}
		}
	}
	return tex;
}

static std::set<std::string> pendingNetTextures;
static epro::mutex pendingNetMutex;

irr::video::ITexture* Game::LoadAvatarTexture(const std::string& filename) {
	if(filename.empty() || !driver) return nullptr;
	std::string localRel = "textures/avatars/" + filename;
	bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
	auto tex = driver->getTexture(localRel.c_str());
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	if(tex) return tex;

	// Check if already queued or downloading in background (cap at 4 concurrent downloads to avoid thread exhaustion)
	{
		std::lock_guard<epro::mutex> lk(pendingNetMutex);
		if(pendingNetTextures.find(filename) != pendingNetTextures.end() || pendingNetTextures.size() >= 4) {
			return nullptr;
		}
		pendingNetTextures.insert(filename);
	}

	// Download asynchronously without blocking the UI thread
	std::thread([filename, localRel]() {
		Utils::MakeDirectory(EPRO_TEXT("textures"));
		Utils::MakeDirectory(EPRO_TEXT("textures/avatars"));
		std::vector<std::string> hosts = { "https://anidimension.online", "http://66.92.168.136:8080" };
		auto curl = curl_easy_init();
		if(curl) {
			for(const auto& host : hosts) {
				std::string url = host + "/api/avatars/" + filename;
				std::string bytes;
				curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
				curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 2L);
				curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
				curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
				curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
				curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
				curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
				curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
				curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
				long code = 0;
				auto res = curl_easy_perform(curl);
				curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
				if(res == CURLE_OK && code == 200 && !bytes.empty()) {
					std::ofstream out(localRel, std::ios::binary);
					if(out) {
						out.write(bytes.data(), bytes.size());
						out.close();
					}
					break;
				}
			}
			curl_easy_cleanup(curl);
		}
		std::lock_guard<epro::mutex> lk(pendingNetMutex);
		pendingNetTextures.erase(filename);
	}).detach();

	return nullptr;
}

irr::video::ITexture* Game::LoadCharacterTexture(const std::string& filename) {
	if(filename.empty() || !driver) return nullptr;
	std::vector<std::string> localPaths = {
		"textures/characters/dm/" + filename,
		"textures/characters/gx/" + filename,
		"textures/characters/" + filename
	};
	for(const auto& path : localPaths) {
		auto tex = driver->getTexture(path.c_str());
		if(tex) return tex;
	}

	{
		std::lock_guard<epro::mutex> lk(pendingNetMutex);
		if(pendingNetTextures.find("char_" + filename) != pendingNetTextures.end()) {
			return nullptr;
		}
		pendingNetTextures.insert("char_" + filename);
	}

	std::thread([filename, localPaths]() {
		Utils::MakeDirectory(EPRO_TEXT("textures"));
		Utils::MakeDirectory(EPRO_TEXT("textures/characters"));
		Utils::MakeDirectory(EPRO_TEXT("textures/characters/dm"));
		Utils::MakeDirectory(EPRO_TEXT("textures/characters/gx"));

		std::vector<std::string> hosts = { "https://anidimension.online", "http://66.92.168.136:8080" };
		auto curl = curl_easy_init();
		if(curl) {
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 2L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);

			for(const auto& host : hosts) {
				bool downloaded = false;
				for(const auto& rel : localPaths) {
					std::string url = host + "/" + rel;
					std::string bytes;
					curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
					curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
					long code = 0;
					auto res = curl_easy_perform(curl);
					curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
					if(res == CURLE_OK && code == 200 && !bytes.empty()) {
						std::ofstream out(rel, std::ios::binary);
						if(out) {
							out.write(bytes.data(), bytes.size());
							out.close();
						}
						downloaded = true;
						break;
					}
				}
				if(downloaded) break;
			}
			curl_easy_cleanup(curl);
		}
		std::lock_guard<epro::mutex> lk(pendingNetMutex);
		pendingNetTextures.erase("char_" + filename);
	}).detach();

	return nullptr;
}

irr::video::ITexture* Game::LoadMedalTexture(int npcLevel) {
	if(npcLevel <= 0 || !driver) return nullptr;
	std::string filename = "Npc_" + std::to_string(npcLevel) + ".png";
	std::string localRel = "textures/medals/" + filename;
	auto tex = driver->getTexture(localRel.c_str());
	if(tex) return tex;

	Utils::MakeDirectory(EPRO_TEXT("textures"));
	Utils::MakeDirectory(EPRO_TEXT("textures/medals"));
	std::vector<std::string> hosts = { "https://anidimension.online", "http://66.92.168.136:8080" };
	auto curl = curl_easy_init();
	if(curl) {
		for(const auto& host : hosts) {
			std::string url = host + "/api/medals/img/" + filename;
			std::string bytes;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			long code = 0;
			auto res = curl_easy_perform(curl);
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
			if(res == CURLE_OK && code == 200 && !bytes.empty()) {
				std::ofstream out(localRel, std::ios::binary);
				if(out) {
					out.write(bytes.data(), bytes.size());
					out.close();
					tex = driver->getTexture(localRel.c_str());
				}
				if(!tex && device && device->getFileSystem()) {
					auto* memFile = device->getFileSystem()->createMemoryReadFile(
						const_cast<char*>(bytes.data()), static_cast<irr::s32>(bytes.size()), localRel.c_str(), false);
					if(memFile) {
						tex = driver->getTexture(memFile);
						memFile->drop();
					}
				}
				if(tex) break;
			}
		}
		curl_easy_cleanup(curl);
	}
	return tex;
}

void Game::HideAllEcosystemScreens() {
	if(wMainMenu) wMainMenu->setVisible(false);
	if(wLobbyLogsModal) wLobbyLogsModal->setVisible(false);
	if(wStoreMenu) wStoreMenu->setVisible(false);
	if(wStoreDonations) wStoreDonations->setVisible(false);
	if(wStoreAvatars) wStoreAvatars->setVisible(false);
	if(wStoreBoosters) wStoreBoosters->setVisible(false);
	if(wStoreVip) wStoreVip->setVisible(false);
	if(wStoreCards) wStoreCards->setVisible(false);
	if(wStorePacks) wStorePacks->setVisible(false);
	if(wPlayerProfile) wPlayerProfile->setVisible(false);
	if(wProfileInfo) wProfileInfo->setVisible(false);
	if(wProfileMedals) wProfileMedals->setVisible(false);
	if(wProfileAvatars) wProfileAvatars->setVisible(false);
	if(wMyAvaHelpModal) wMyAvaHelpModal->setVisible(false);
	if(wEventsHub) wEventsHub->setVisible(false);
	if(wAttendanceEvent) wAttendanceEvent->setVisible(false);
	if(wEventsMenu) wEventsMenu->setVisible(false);
	if(wOrbsEvent) wOrbsEvent->setVisible(false);
	if(wClansMenu) wClansMenu->setVisible(false);
	if(wClanDetail) wClanDetail->setVisible(false);
	if(wMailbox) wMailbox->setVisible(false);
	if(wRankingMenu) wRankingMenu->setVisible(false);
	if(wAdventureMode) wAdventureMode->setVisible(false);
	if(wRoomListPlaceholder) wRoomListPlaceholder->setVisible(false);
	if(wLanWindow) wLanWindow->setVisible(false);
	if(wCreateHost) wCreateHost->setVisible(false);
	if(wHostPrepare) wHostPrepare->setVisible(false);
	if(wHostPrepareR) wHostPrepareR->setVisible(false);
	if(wHostPrepareL) wHostPrepareL->setVisible(false);
	if(wDuelReward) wDuelReward->setVisible(false);
	if(wSinglePlay) wSinglePlay->setVisible(false);
	if(wReplay) wReplay->setVisible(false);
	if(wRules) wRules->setVisible(false);
	if(wConfirmPurchase) wConfirmPurchase->setVisible(false);
	if(wPackPoolOverlay) wPackPoolOverlay->setVisible(false);
	if(wAvatarPreviewOverlay) wAvatarPreviewOverlay->setVisible(false);
	if(wPackRevealOverlay) wPackRevealOverlay->setVisible(false);
	if(pnlClanCreate) pnlClanCreate->setVisible(false);
}

void Game::PopulateEconomyScreens() {
	auto makeCanvas = [&](irr::gui::IGUIStaticText*& canvas) {
		canvas = env->addStaticText(L"", irr::core::recti(0, 0, window_size.Width, window_size.Height), false, false, 0, -1, false);
		canvas->setDrawBackground(false);
		canvas->setVisible(false);
	};
	auto makePanel = [&](irr::gui::IGUIElement* parent) {
		auto p = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, parent, -1, true);
		p->setBackgroundColor(irr::video::SColor(190, 10, 15, 28));
		return p;
	};
	auto styleDarkBtn = [&](irr::gui::IGUIButton* b) {
		if(!b) return;
		b->setImage(tFlatBtnDark);
		b->setPressedImage(tFlatBtnDark);
		b->setScaleImage(true);
		b->setUseAlphaChannel(true);
		b->setDrawBorder(false);
		if(loginCardDescFont) b->setOverrideFont(loginCardDescFont);
		else if(loginBtnFont) b->setOverrideFont(loginBtnFont);
		else if(loginUiFont) b->setOverrideFont(loginUiFont);
	};
	auto styleCyanBtn = [&](irr::gui::IGUIButton* b) {
		if(!b) return;
		b->setImage(tFlatBtnDark);
		b->setPressedImage(tFlatBtnDark);
		b->setScaleImage(true);
		b->setUseAlphaChannel(true);
		b->setDrawBorder(false);
		b->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) b->setOverrideFont(loginCardDescFont);
		else if(loginBtnFont) b->setOverrideFont(loginBtnFont);
		else if(loginUiFont) b->setOverrideFont(loginUiFont);
	};
	auto stylePurpBtn = [&](irr::gui::IGUIButton* b) {
		if(!b) return;
		b->setImage(tFlatBtnDark);
		b->setPressedImage(tFlatBtnDark);
		b->setScaleImage(true);
		b->setUseAlphaChannel(true);
		b->setDrawBorder(false);
		b->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
		if(loginCardDescFont) b->setOverrideFont(loginCardDescFont);
		else if(loginBtnFont) b->setOverrideFont(loginBtnFont);
		else if(loginUiFont) b->setOverrideFont(loginUiFont);
	};
	auto styleEmerBtn = [&](irr::gui::IGUIButton* b) {
		if(!b) return;
		b->setImage(tFlatBtnDark);
		b->setPressedImage(tFlatBtnDark);
		b->setScaleImage(true);
		b->setUseAlphaChannel(true);
		b->setDrawBorder(false);
		b->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		if(loginCardDescFont) b->setOverrideFont(loginCardDescFont);
		else if(loginBtnFont) b->setOverrideFont(loginBtnFont);
		else if(loginUiFont) b->setOverrideFont(loginUiFont);
	};
	if(btnLoginSubmit) { styleEmerBtn(btnLoginSubmit); }
	if(btnLoginExit) { styleDarkBtn(btnLoginExit); btnLoginExit->setOverrideColor(irr::video::SColor(255, 248, 113, 113)); }
	if(!tBgInterfaces) {
		tBgInterfaces = driver->getTexture("textures/bg_interfaces.png");
	}

	// 1. Store Menu (dedicated full-screen 3x2 neon cards matching Perfil Hub)
	makeCanvas(wStoreMenu);
	stStoreTitle = env->addStaticText(L"TIENDA ANI DIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wStoreMenu);
	stStoreTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stStoreTitle->setOverrideFont(loginTitleFont);
	stStoreDesc = env->addStaticText(L"Adquiere avatares exclusivos, potenciadores, pases VIP, sobres y cartas individuales para equipar tu cuenta.", irr::core::recti(0, 0, 10, 10), false, true, wStoreMenu);
	stStoreDesc->setWordWrap(true);
	stStoreDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	stStoreBalance = env->addStaticText(L"StarShips: 0 SS", irr::core::recti(0, 0, 10, 10), false, false, wStoreMenu);
	stStoreBalance->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stStoreBalance->setVisible(false);
	stStoreBalanceCD = env->addStaticText(L"Cristales: 0 CD", irr::core::recti(0, 0, 10, 10), false, false, wStoreMenu);
	stStoreBalanceCD->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stStoreBalanceCD->setVisible(false);
	btnStoreBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreMenu, BUTTON_STORE_BACK, L"Volver a Perfil");
	styleDarkBtn(btnStoreBack);
	{
		const char* stIcons[6] = {
			"textures/shop3.png", "textures/avatars/AVA-001.png", "textures/starships.png",
			"textures/vip/vip_platino.png", "textures/blue_eyes_dragon.png", "textures/red_eyes_dragon.png"
		};
		const wchar_t* stTitles[6] = {
			L"Donaciones & Cristales (CD)", L"Avatares", L"Potenciadores",
			L"Pases VIP", L"Sobres de Cartas", L"Cartas"
		};
		const wchar_t* stDescs[6] = {
			L"Adquiere paquetes oficiales de Cristales Dimensionales (CD) en d\u00F3lares para sustentar el servidor y equipar tu personaje.",
			L"Colecciona avatares exclusivos con bonificaciones base de EXP, StarShips y Luck. Cada compra es una instancia \u00FAnica en tu perfil.",
			L"Mejora las estad\u00EDsticas de EXP, StarShips y Luck de tu avatar activo hasta los l\u00EDmites m\u00E1ximos (300% / 300% / 100%).",
			L"Membres\u00EDas semanales (7 d\u00EDas) Bronce, Plata, Oro y Platino con bonos extra de EXP, StarShips y Luck adquiribles con CD.",
			L"Paquetes tem\u00E1ticos y sobres especiales para expandir tu colecci\u00F3n de cartas en tu inventario.",
			L"Adquiere cartas individuales directamente con StarShips para completar las estrategias de tus decks."
		};
		const wchar_t* stBtns[6] = {
			L"Adquirir Cristales (CD)", L"Explorar Avatares", L"Explorar Potenciadores",
			L"Ver Pases VIP", L"Ver Sobres de Cartas", L"Ver Cartas"
		};
		const int stIds[6] = {
			BUTTON_STORE_DONATIONS, BUTTON_STORE_AVATARS, BUTTON_STORE_BOOSTERS,
			BUTTON_STORE_VIP, BUTTON_STORE_PACKS, BUTTON_STORE_CARDS
		};
		const irr::video::SColor stColors[6] = {
			irr::video::SColor(255, 56, 189, 248), irr::video::SColor(255, 192, 132, 252),
			irr::video::SColor(255, 251, 191, 36), irr::video::SColor(255, 251, 191, 36),
			irr::video::SColor(255, 192, 132, 252), irr::video::SColor(255, 52, 211, 153)
		};
		bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, true);
		driver->setTextureCreationFlag(irr::video::ETCF_OPTIMIZED_FOR_QUALITY, true);
		for(int si = 0; si < 6; ++si) {
			wStoreHubCards[si] = makePanel(wStoreMenu);
			imgStoreHubIcons[si] = env->addImage(irr::core::recti(0, 0, 64, 64), wStoreHubCards[si], -1, 0, true);
			imgStoreHubIcons[si]->setScaleImage(true);
			imgStoreHubIcons[si]->setUseAlphaChannel(true);
			if(auto sTex = driver->getTexture(stIcons[si])) {
				imgStoreHubIcons[si]->setImage(sTex);
			}
			stStoreHubTitles[si] = env->addStaticText(stTitles[si], irr::core::recti(0, 0, 10, 10), false, false, wStoreHubCards[si]);
			stStoreHubTitles[si]->setOverrideColor(stColors[si]);
			if(loginCardTitleFont) stStoreHubTitles[si]->setOverrideFont(loginCardTitleFont);
			else if(loginBtnFont) stStoreHubTitles[si]->setOverrideFont(loginBtnFont);
			else if(loginUiFont) stStoreHubTitles[si]->setOverrideFont(loginUiFont);
			stStoreHubDescs[si] = env->addStaticText(stDescs[si], irr::core::recti(0, 0, 10, 10), false, true, wStoreHubCards[si]);
			stStoreHubDescs[si]->setWordWrap(true);
			stStoreHubDescs[si]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			if(loginCardDescFont) stStoreHubDescs[si]->setOverrideFont(loginCardDescFont);
			else if(loginLogTimeFont) stStoreHubDescs[si]->setOverrideFont(loginLogTimeFont);
			else if(loginDescFont) stStoreHubDescs[si]->setOverrideFont(loginDescFont);
			btnStoreHubActions[si] = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreHubCards[si], stIds[si], stBtns[si]);
			styleDarkBtn(btnStoreHubActions[si]);
			btnStoreHubActions[si]->setOverrideColor(stColors[si]);
			if(loginCardDescFont) btnStoreHubActions[si]->setOverrideFont(loginCardDescFont);
			else if(loginLogTimeFont) btnStoreHubActions[si]->setOverrideFont(loginLogTimeFont);
		}
		btnStoreHubPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreMenu, BUTTON_STORE_HUB_PREV, L"Anterior");
		stStoreHubPage = env->addStaticText(L"P\u00E1gina 1 / 2", irr::core::recti(0, 0, 10, 10), false, false, wStoreMenu);
		stStoreHubPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stStoreHubPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		btnStoreHubNext = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreMenu, BUTTON_STORE_HUB_NEXT, L"Siguiente");
		styleDarkBtn(btnStoreHubPrev);
		styleDarkBtn(btnStoreHubNext);
		if(loginCardDescFont) {
			btnStoreHubPrev->setOverrideFont(loginCardDescFont);
			btnStoreHubNext->setOverrideFont(loginCardDescFont);
		}
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	}

	// 1b. Store Donations & Cristales (CD) (5 cards matching web Imagen 6)
	makeCanvas(wStoreDonations);
	stStoreDonTitle = env->addStaticText(L"DONACIONES & CRISTALES DIMENSIONALES (CD)", irr::core::recti(0, 0, 10, 10), false, false, wStoreDonations);
	stStoreDonTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stStoreDonTitle->setOverrideFont(loginTitleFont);
	stStoreDonDesc = env->addStaticText(L"Adquiere Cristales Dimensionales (CD) para sustentar el servidor, comprar Pases VIP, Avatares, Potenciadores y Cartas exclusivas.", irr::core::recti(0, 0, 10, 10), false, true, wStoreDonations);
	stStoreDonDesc->setWordWrap(true);
	stStoreDonDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	btnStoreDonBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreDonations, BUTTON_STORE_DON_BACK, L"Volver a Tienda");
	styleDarkBtn(btnStoreDonBack);
	{
		const char* donImgs[5] = { "textures/shop1.png", "textures/shop2.png", "textures/shop3.png", "textures/shop4.png", "textures/shop5.png" };
		const wchar_t* donNames[5] = { L"Fragmento Dimensional", L"Cofre Dimensional", L"Orbe Legendario", L"Arqueta Imperial", L"B\u00F3veda del Fara\u00F3n" };
		const wchar_t* donAmts[5] = { L"100 CD", L"210 CD", L"550 CD", L"1,150 CD", L"2,400 CD" };
		const wchar_t* donDescs[5] = { L"", L"", L"", L"", L"" };
		const wchar_t* donPrices[5] = { L"$4.99 USD", L"$9.99 USD", L"$24.99 USD", L"$49.99 USD", L"$99.99 USD" };
		bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
		for(int di = 0; di < 5; ++di) {
			wDonCards[di] = makePanel(wStoreDonations);
			imgDonIcons[di] = env->addImage(irr::core::recti(0, 0, 64, 64), wDonCards[di], -1, 0, true);
			imgDonIcons[di]->setScaleImage(true);
			imgDonIcons[di]->setUseAlphaChannel(true);
			if(auto dt = driver->getTexture(donImgs[di])) imgDonIcons[di]->setImage(dt);
			stDonTitles[di] = env->addStaticText(donNames[di], irr::core::recti(0, 0, 10, 10), false, false, wDonCards[di]);
			stDonTitles[di]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			stDonTitles[di]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
			if(loginCardTitleFont) stDonTitles[di]->setOverrideFont(loginCardTitleFont);
			else if(loginUiFont) stDonTitles[di]->setOverrideFont(loginUiFont);
			stDonAmounts[di] = env->addStaticText(donAmts[di], irr::core::recti(0, 0, 10, 10), false, false, wDonCards[di]);
			stDonAmounts[di]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			stDonAmounts[di]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			if(loginTitleFont) stDonAmounts[di]->setOverrideFont(loginTitleFont);
			else if(loginCardTitleFont) stDonAmounts[di]->setOverrideFont(loginCardTitleFont);
			stDonDescs[di] = env->addStaticText(donDescs[di], irr::core::recti(0, 0, 10, 10), false, true, wDonCards[di]);
			stDonDescs[di]->setWordWrap(true);
			stDonDescs[di]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			if(loginCardDescFont) stDonDescs[di]->setOverrideFont(loginCardDescFont);
			else if(loginDescFont) stDonDescs[di]->setOverrideFont(loginDescFont);
			stDonPrices[di] = env->addStaticText(donPrices[di], irr::core::recti(0, 0, 10, 10), false, false, wDonCards[di]);
			stDonPrices[di]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			stDonPrices[di]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
			if(loginTitleFont) stDonPrices[di]->setOverrideFont(loginTitleFont);
			else if(loginCardTitleFont) stDonPrices[di]->setOverrideFont(loginCardTitleFont);
			btnDonSolicitar[di] = env->addButton(irr::core::recti(0, 0, 10, 10), wDonCards[di], BUTTON_STORE_DON_0 + di, L"Solicitar");
			styleDarkBtn(btnDonSolicitar[di]);
			btnDonSolicitar[di]->setImage(nullptr);
			btnDonSolicitar[di]->setVisible(false);
			btnDonSolicitar[di]->setPressedImage(nullptr);
			btnDonSolicitar[di]->setDrawBorder(true);
			btnDonSolicitar[di]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			if(loginCardDescFont) btnDonSolicitar[di]->setOverrideFont(loginCardDescFont);
		}
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	}

	// 2. Store Avatars (5x2 card grid + search + pagination)
	makeCanvas(wStoreAvatars);
	stStoreAvaTitle = env->addStaticText(L"AVATARES", irr::core::recti(0, 0, 10, 10), false, false, wStoreAvatars);
	stStoreAvaTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stStoreAvaTitle->setOverrideFont(loginTitleFont);
	stStoreAvaBalance = env->addStaticText(L"StarShips: 0 SS", irr::core::recti(0, 0, 10, 10), false, false, wStoreAvatars);
	stStoreAvaBalance->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stStoreAvaBalance->setVisible(false);
	stStoreAvaBalanceCD = env->addStaticText(L"Cristales: 0 CD", irr::core::recti(0, 0, 10, 10), false, false, wStoreAvatars);
	stStoreAvaBalanceCD->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stStoreAvaBalanceCD->setVisible(false);
	stStoreAvaBanner = env->addStaticText(L"Cada avatar llega a tu Buz\u00F3n como personaje \u00FAnico. Toca la imagen para verlo en grande. M\u00E1x: 300% EXP \u2022 300% SS \u2022 100% Luck.", irr::core::recti(0, 0, 10, 10), false, true, wStoreAvatars);
	stStoreAvaBanner->setWordWrap(true);
	stStoreAvaBanner->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	ebStoreAvaSearch = env->addEditBox(L"", irr::core::recti(0, 0, 10, 10), true, wStoreAvatars);
	btnStoreAvaSearch = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreAvatars, BUTTON_STORE_AVA_SEARCH, L"Buscar");
	btnStoreAvaBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreAvatars, BUTTON_STORE_AVA_BACK, L"Volver a Tienda");
	styleDarkBtn(btnStoreAvaSearch);
	styleDarkBtn(btnStoreAvaBack);
	for(int i = 0; i < 10; ++i) {
		wAvaCards[i] = makePanel(wStoreAvatars);
		imgAvaCardIcons[i] = env->addImage(irr::core::recti(0, 0, 64, 64), wAvaCards[i], -1, 0, true);
		imgAvaCardIcons[i]->setScaleImage(true);
		imgAvaCardIcons[i]->setUseAlphaChannel(true);
		btnAvaCardPreview[i] = env->addButton(irr::core::recti(0, 0, 64, 64), wAvaCards[i], BUTTON_STORE_AVA_PREVIEW_0 + i, L"");
		btnAvaCardPreview[i]->setImage(tFlatBtnTrans);
		btnAvaCardPreview[i]->setPressedImage(tFlatBtnTrans);
		btnAvaCardPreview[i]->setScaleImage(true);
		btnAvaCardPreview[i]->setUseAlphaChannel(true);
		btnAvaCardPreview[i]->setDrawBorder(false);
		stAvaCardTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAvaCards[i]);
		stAvaCardTitles[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardTitleFont) stAvaCardTitles[i]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stAvaCardTitles[i]->setOverrideFont(loginUiFont);
		stAvaCardStats[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAvaCards[i]);
		stAvaCardStats[i]->setWordWrap(true);
		stAvaCardStats[i]->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
		if(loginCardDescFont) stAvaCardStats[i]->setOverrideFont(loginCardDescFont);
		btnAvaCardBuySS[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wAvaCards[i], BUTTON_STORE_AVA_SS_0 + i, L"Comprar SS");
		btnAvaCardBuyCD[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wAvaCards[i], BUTTON_STORE_AVA_CD_0 + i, L"Comprar CD");
		styleDarkBtn(btnAvaCardBuySS[i]);
		btnAvaCardBuySS[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		if(loginCardDescFont) btnAvaCardBuySS[i]->setOverrideFont(loginCardDescFont);
		styleDarkBtn(btnAvaCardBuyCD[i]);
		btnAvaCardBuyCD[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) btnAvaCardBuyCD[i]->setOverrideFont(loginCardDescFont);
	}
	wAvatarPreviewOverlay = makePanel(wStoreAvatars);
	wAvatarPreviewOverlay->setBackgroundColor(irr::video::SColor(255, 10, 16, 32));
	wAvatarPreviewOverlay->setVisible(false);
	imgAvatarPreview = env->addImage(irr::core::recti(0, 0, 256, 340), wAvatarPreviewOverlay, -1, 0, true);
	imgAvatarPreview->setScaleImage(true);
	imgAvatarPreview->setUseAlphaChannel(true);
	stAvatarPreviewName = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAvatarPreviewOverlay);
	stAvatarPreviewName->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stAvatarPreviewName->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardTitleFont) stAvatarPreviewName->setOverrideFont(loginCardTitleFont);
	else if(loginTitleFont) stAvatarPreviewName->setOverrideFont(loginTitleFont);
	stAvatarPreviewStats = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wAvatarPreviewOverlay);
	stAvatarPreviewStats->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stAvatarPreviewStats->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
	if(loginCardDescFont) stAvatarPreviewStats->setOverrideFont(loginCardDescFont);
	btnAvatarPreviewClose = env->addButton(irr::core::recti(0, 0, 10, 10), wAvatarPreviewOverlay, BUTTON_AVA_PREVIEW_CLOSE, L"Cerrar");
	styleCyanBtn(btnAvatarPreviewClose);
	if(loginCardDescFont) btnAvatarPreviewClose->setOverrideFont(loginCardDescFont);
	btnStoreAvaPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreAvatars, BUTTON_STORE_AVA_PREV, L"Anterior");
	stStoreAvaPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wStoreAvatars);
	stStoreAvaPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stStoreAvaPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnStoreAvaNext = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreAvatars, BUTTON_STORE_AVA_NEXT, L"Siguiente");
	styleDarkBtn(btnStoreAvaPrev);
	styleDarkBtn(btnStoreAvaNext);
	if(loginCardDescFont) {
		btnStoreAvaPrev->setOverrideFont(loginCardDescFont);
		stStoreAvaPage->setOverrideFont(loginCardDescFont);
		btnStoreAvaNext->setOverrideFont(loginCardDescFont);
	}

	// 3. Store Boosters (5x2 card grid + filter tabs + pagination, Imagen 8)
	makeCanvas(wStoreBoosters);
	stStoreBstTitle = env->addStaticText(L"POTENCIADORES DE AVATAR", irr::core::recti(0, 0, 10, 10), false, false, wStoreBoosters);
	stStoreBstTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stStoreBstTitle->setOverrideFont(loginTitleFont);
	stStoreBstBalance = env->addStaticText(L"StarShips: 0 SS", irr::core::recti(0, 0, 10, 10), false, false, wStoreBoosters);
	stStoreBstBalance->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stStoreBstBalance->setVisible(false);
	stStoreBstBalanceCD = env->addStaticText(L"Cristales: 0 CD", irr::core::recti(0, 0, 10, 10), false, false, wStoreBoosters);
	stStoreBstBalanceCD->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stStoreBstBalanceCD->setVisible(false);
	stStoreBstBanner = env->addStaticText(L"Llegan a tu Buz\u00F3n y al reclamarlos se suman exclusivamente a tu Avatar Activo. L\u00EDmites: 300% EXP \u2022 300% SS \u2022 100% Luck.", irr::core::recti(0, 0, 10, 10), false, true, wStoreBoosters);
	stStoreBstBanner->setWordWrap(true);
	stStoreBstBanner->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	{
		const wchar_t* fLbls[4] = { L"Todos", L"EXP", L"StarShips", L"Luck" };
		for(int fi = 0; fi < 4; ++fi) {
			btnStoreBstFilt[fi] = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreBoosters, BUTTON_STORE_BST_FILT_ALL + fi, fLbls[fi]);
			styleDarkBtn(btnStoreBstFilt[fi]);
			if(loginCardDescFont) btnStoreBstFilt[fi]->setOverrideFont(loginCardDescFont);
		}
	}
	btnStoreBstBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreBoosters, BUTTON_STORE_BST_BACK, L"Volver a Tienda");
	styleDarkBtn(btnStoreBstBack);
	for(int i = 0; i < 10; ++i) {
		wBstCards[i] = makePanel(wStoreBoosters);
		imgBstCardIcons[i] = env->addImage(irr::core::recti(0, 0, 48, 48), wBstCards[i], -1, 0, true);
		imgBstCardIcons[i]->setScaleImage(true);
		imgBstCardIcons[i]->setUseAlphaChannel(true);
		stBstCardTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wBstCards[i]);
		stBstCardTitles[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardTitleFont) stBstCardTitles[i]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stBstCardTitles[i]->setOverrideFont(loginUiFont);
		stBstCardStats[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wBstCards[i]);
		stBstCardStats[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		stBstCardStats[i]->setVisible(false);
		btnBstCardBuySS[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wBstCards[i], BUTTON_STORE_BST_SS_0 + i, L"Comprar SS");
		btnBstCardBuyCD[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wBstCards[i], BUTTON_STORE_BST_CD_0 + i, L"Comprar CD");
		styleDarkBtn(btnBstCardBuySS[i]);
		btnBstCardBuySS[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		styleDarkBtn(btnBstCardBuyCD[i]);
		btnBstCardBuyCD[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) {
			btnBstCardBuySS[i]->setOverrideFont(loginCardDescFont);
			btnBstCardBuyCD[i]->setOverrideFont(loginCardDescFont);
		}
	}
	btnStoreBstPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreBoosters, BUTTON_STORE_BST_PREV, L"Anterior");
	stStoreBstPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wStoreBoosters);
	stStoreBstPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stStoreBstPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnStoreBstNext = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreBoosters, BUTTON_STORE_BST_NEXT, L"Siguiente");
	styleDarkBtn(btnStoreBstPrev);
	styleDarkBtn(btnStoreBstNext);
	if(loginCardDescFont) {
		btnStoreBstPrev->setOverrideFont(loginCardDescFont);
		stStoreBstPage->setOverrideFont(loginCardDescFont);
		btnStoreBstNext->setOverrideFont(loginCardDescFont);
	}

	// 3b. Store VIP (4-column card grid, Imagen 9)
	makeCanvas(wStoreVip);
	stStoreVipTitle = env->addStaticText(L"PASES VIP SEMANALES", irr::core::recti(0, 0, 10, 10), false, false, wStoreVip);
	stStoreVipTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stStoreVipTitle->setOverrideFont(loginTitleFont);
	stStoreVipBalance = env->addStaticText(L"StarShips: 0 SS", irr::core::recti(0, 0, 10, 10), false, false, wStoreVip);
	stStoreVipBalance->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stStoreVipBalance->setVisible(false);
	stStoreVipBalanceCD = env->addStaticText(L"Cristales: 0 CD", irr::core::recti(0, 0, 10, 10), false, false, wStoreVip);
	stStoreVipBalanceCD->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stStoreVipBalanceCD->setVisible(false);
	stStoreVipActive = env->addStaticText(L"Sin VIP activo", irr::core::recti(0, 0, 10, 10), false, true, wStoreVip);
	stStoreVipActive->setWordWrap(true);
	stStoreVipActive->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardDescFont) stStoreVipActive->setOverrideFont(loginCardDescFont);
	btnStoreVipBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreVip, BUTTON_STORE_VIP_BACK, L"Volver a Tienda");
	styleDarkBtn(btnStoreVipBack);
	for(int i = 0; i < 6; ++i) {
		wVipCards[i] = makePanel(wStoreVip);
		imgVipCardIcons[i] = env->addImage(irr::core::recti(0, 0, 64, 64), wVipCards[i], -1, 0, true);
		imgVipCardIcons[i]->setScaleImage(true);
		imgVipCardIcons[i]->setUseAlphaChannel(true);
		stVipCardTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wVipCards[i]);
		stVipCardTitles[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		if(loginCardTitleFont) stVipCardTitles[i]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stVipCardTitles[i]->setOverrideFont(loginUiFont);
		stVipCardDescs[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wVipCards[i]);
		stVipCardDescs[i]->setWordWrap(true);
		stVipCardDescs[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stVipCardDescs[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stVipCardDescs[i]->setOverrideFont(loginDescFont);
		stVipCardPrices[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wVipCards[i]);
		stVipCardPrices[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		stVipCardPrices[i]->setVisible(false);
		btnVipCardBuy[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wVipCards[i], BUTTON_STORE_VIP_BUY_0 + i, L"Comprar CD");
		styleDarkBtn(btnVipCardBuy[i]);
		btnVipCardBuy[i]->setImage(nullptr);
		btnVipCardBuy[i]->setPressedImage(nullptr);
		btnVipCardBuy[i]->setDrawBorder(true);
		btnVipCardBuy[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) btnVipCardBuy[i]->setOverrideFont(loginCardDescFont);
	}

	// 3c. Store Cards (5x2 card grid + search + currency filter + pagination)
	makeCanvas(wStoreCards);
	stStoreCardsTitle = env->addStaticText(L"TIENDA DE CARTAS", irr::core::recti(0, 0, 10, 10), false, false, wStoreCards);
	stStoreCardsTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stStoreCardsTitle->setOverrideFont(loginTitleFont);
	stStoreCardsBalance = env->addStaticText(L"StarShips: 0 SS", irr::core::recti(0, 0, 10, 10), false, false, wStoreCards);
	stStoreCardsBalance->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stStoreCardsBalance->setVisible(false);
	stStoreCardsBalanceCD = env->addStaticText(L"Cristales: 0 CD", irr::core::recti(0, 0, 10, 10), false, false, wStoreCards);
	stStoreCardsBalanceCD->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stStoreCardsBalanceCD->setVisible(false);
	stStoreCardsBanner = env->addStaticText(L"Adquiere cartas individuales (l\u00EDmite 1 copia por usuario). Cada compra se env\u00EDa a tu Buz\u00F3n.", irr::core::recti(0, 0, 10, 10), false, true, wStoreCards);
	stStoreCardsBanner->setWordWrap(true);
	stStoreCardsBanner->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	ebStoreCardSearch = env->addEditBox(L"", irr::core::recti(0, 0, 10, 10), true, wStoreCards);
	btnStoreCardSearch = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreCards, BUTTON_STORE_CARD_SEARCH, L"Buscar");
	styleDarkBtn(btnStoreCardSearch);
	if(loginCardDescFont) btnStoreCardSearch->setOverrideFont(loginCardDescFont);
	{
		const wchar_t* cLbls[3] = { L"Todas", L"StarShips (SS)", L"Cristales (CD)" };
		for(int fi = 0; fi < 3; ++fi) {
			btnStoreCardFilt[fi] = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreCards, BUTTON_STORE_CARD_FILT_ALL + fi, cLbls[fi]);
			styleDarkBtn(btnStoreCardFilt[fi]);
			if(loginCardDescFont) btnStoreCardFilt[fi]->setOverrideFont(loginCardDescFont);
		}
	}
	btnStoreCardBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreCards, BUTTON_STORE_CARD_BACK, L"Volver a Tienda");
	styleDarkBtn(btnStoreCardBack);
	for(int i = 0; i < 14; ++i) {
		wCardCards[i] = makePanel(wStoreCards);
		imgCardCardArts[i] = env->addImage(irr::core::recti(0, 0, 64, 92), wCardCards[i], -1, 0, true);
		imgCardCardArts[i]->setScaleImage(true);
		stCardCardTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wCardCards[i]);
		stCardCardTitles[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardTitleFont) stCardCardTitles[i]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stCardCardTitles[i]->setOverrideFont(loginUiFont);
		stCardCardMeta[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wCardCards[i]);
		stCardCardMeta[i]->setWordWrap(true);
		stCardCardMeta[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stCardCardMeta[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stCardCardMeta[i]->setOverrideFont(loginDescFont);
		btnCardCardBuySS[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wCardCards[i], BUTTON_STORE_CARD_SS_0 + i, L"Comprar SS");
		btnCardCardBuyCD[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wCardCards[i], BUTTON_STORE_CARD_CD_0 + i, L"Comprar CD");
		styleDarkBtn(btnCardCardBuySS[i]);
		btnCardCardBuySS[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		styleDarkBtn(btnCardCardBuyCD[i]);
		btnCardCardBuyCD[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) {
			btnCardCardBuySS[i]->setOverrideFont(loginCardDescFont);
			btnCardCardBuyCD[i]->setOverrideFont(loginCardDescFont);
		}
	}
	btnStoreCardPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreCards, BUTTON_STORE_CARD_PREV, L"Anterior");
	stStoreCardPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wStoreCards);
	stStoreCardPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stStoreCardPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnStoreCardNext = env->addButton(irr::core::recti(0, 0, 10, 10), wStoreCards, BUTTON_STORE_CARD_NEXT, L"Siguiente");
	styleDarkBtn(btnStoreCardPrev);
	styleDarkBtn(btnStoreCardNext);
	if(loginCardDescFont) {
		btnStoreCardPrev->setOverrideFont(loginCardDescFont);
		stStoreCardPage->setOverrideFont(loginCardDescFont);
		btnStoreCardNext->setOverrideFont(loginCardDescFont);
	}

	// 3d. Store Packs (4x2 card grid + search + pagination + visual pool overlay)
	makeCanvas(wStorePacks);
	stStorePacksTitle = env->addStaticText(L"SOBRES DE EXPANSI\u00D3N", irr::core::recti(0, 0, 10, 10), false, false, wStorePacks);
	stStorePacksTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stStorePacksTitle->setOverrideFont(loginTitleFont);
	stStorePacksBalance = env->addStaticText(L"StarShips: 0 SS", irr::core::recti(0, 0, 10, 10), false, false, wStorePacks);
	stStorePacksBalance->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	stStorePacksBalance->setVisible(false);
	stStorePacksBalanceCD = env->addStaticText(L"Cristales: 0 CD", irr::core::recti(0, 0, 10, 10), false, false, wStorePacks);
	stStorePacksBalanceCD->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	stStorePacksBalanceCD->setVisible(false);
	stStorePacksBanner = env->addStaticText(L"Cada sobre entrega 3 cartas aleatorias de su serie directamente a tu inventario seg\u00FAn su probabilidad de drop.", irr::core::recti(0, 0, 10, 10), false, true, wStorePacks);
	stStorePacksBanner->setWordWrap(true);
	stStorePacksBanner->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	ebStorePackSearch = env->addEditBox(L"", irr::core::recti(0, 0, 10, 10), true, wStorePacks);
	btnStorePackSearch = env->addButton(irr::core::recti(0, 0, 10, 10), wStorePacks, BUTTON_STORE_PACK_SEARCH, L"Buscar");
	btnStorePackBack = env->addButton(irr::core::recti(0, 0, 10, 10), wStorePacks, BUTTON_STORE_PACK_BACK, L"Volver a Tienda");
	styleDarkBtn(btnStorePackSearch);
	if(loginCardDescFont) btnStorePackSearch->setOverrideFont(loginCardDescFont);
	styleDarkBtn(btnStorePackBack);
	if(loginCardDescFont) btnStorePackBack->setOverrideFont(loginCardDescFont);
	for(int i = 0; i < 12; ++i) {
		wPackCards[i] = makePanel(wStorePacks);
		imgPackCardArts[i] = env->addImage(irr::core::recti(0, 0, 64, 92), wPackCards[i], -1, 0, true);
		imgPackCardArts[i]->setScaleImage(true);
		stPackCardTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wPackCards[i]);
		stPackCardTitles[i]->setWordWrap(true);
		stPackCardTitles[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardDescFont) stPackCardTitles[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stPackCardTitles[i]->setOverrideFont(loginDescFont);
		stPackCardDescs[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wPackCards[i]);
		stPackCardDescs[i]->setWordWrap(true);
		stPackCardDescs[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stPackCardDescs[i]->setOverrideFont(loginCardDescFont);
		else if(loginLogTimeFont) stPackCardDescs[i]->setOverrideFont(loginLogTimeFont);
		stPackCardProgress[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wPackCards[i]);
		stPackCardProgress[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) stPackCardProgress[i]->setOverrideFont(loginCardDescFont);
		else if(loginLogTimeFont) stPackCardProgress[i]->setOverrideFont(loginLogTimeFont);
		btnPackCardBuy[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wPackCards[i], BUTTON_STORE_PACK_BUY_0 + i, L"Comprar");
		btnPackCardBuyCD[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wPackCards[i], BUTTON_STORE_PACK_BUY_CD_0 + i, L"100 CD");
		btnPackCardView[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wPackCards[i], BUTTON_STORE_PACK_VIEW_0 + i, L"Ver Cartas");
		styleDarkBtn(btnPackCardBuy[i]);
		btnPackCardBuy[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		styleDarkBtn(btnPackCardBuyCD[i]);
		btnPackCardBuyCD[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		styleDarkBtn(btnPackCardView[i]);
		if(loginCardDescFont) {
			btnPackCardBuy[i]->setOverrideFont(loginCardDescFont);
			btnPackCardBuyCD[i]->setOverrideFont(loginCardDescFont);
			btnPackCardView[i]->setOverrideFont(loginCardDescFont);
		}
	}
	wPackPoolOverlay = makePanel(wStorePacks);
	wPackPoolOverlay->setBackgroundColor(irr::video::SColor(245, 9, 15, 32));
	wPackPoolOverlay->setVisible(false);
	stPackPoolTitle = env->addStaticText(L"CARTAS DEL SOBRE", irr::core::recti(0, 0, 10, 10), false, false, wPackPoolOverlay);
	stPackPoolTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginTitleFont) stPackPoolTitle->setOverrideFont(loginTitleFont);
	btnPackPoolClose = env->addButton(irr::core::recti(0, 0, 10, 10), wPackPoolOverlay, BUTTON_PACK_POOL_CLOSE, L"Cerrar");
	styleDarkBtn(btnPackPoolClose);
	if(loginCardDescFont) btnPackPoolClose->setOverrideFont(loginCardDescFont);
	for(int i = 0; i < 12; ++i) {
		wPackPoolCards[i] = makePanel(wPackPoolOverlay);
		imgPackPoolArts[i] = env->addImage(irr::core::recti(0, 0, 64, 92), wPackPoolCards[i], -1, 0, true);
		imgPackPoolArts[i]->setScaleImage(true);
		stPackPoolNames[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wPackPoolCards[i]);
		stPackPoolNames[i]->setWordWrap(true);
		stPackPoolNames[i]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stPackPoolNames[i]->setOverrideFont(loginCardDescFont);
	}
	btnPackPoolPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wPackPoolOverlay, BUTTON_PACK_POOL_PREV, L"Anterior");
	stPackPoolPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wPackPoolOverlay);
	stPackPoolPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stPackPoolPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnPackPoolNext = env->addButton(irr::core::recti(0, 0, 10, 10), wPackPoolOverlay, BUTTON_PACK_POOL_NEXT, L"Siguiente");
	styleDarkBtn(btnPackPoolPrev);
	styleDarkBtn(btnPackPoolNext);
	if(loginCardDescFont) {
		btnPackPoolPrev->setOverrideFont(loginCardDescFont);
		stPackPoolPage->setOverrideFont(loginCardDescFont);
		btnPackPoolNext->setOverrideFont(loginCardDescFont);
	}

	wPackRevealOverlay = makePanel(nullptr);
	wPackRevealOverlay->setBackgroundColor(irr::video::SColor(255, 10, 16, 32));
	wPackRevealOverlay->setVisible(false);
	stPackRevealTitle = env->addStaticText(L"\u00A1SOBRE ABIERTO!", irr::core::recti(0, 0, 10, 10), false, true, wPackRevealOverlay);
	stPackRevealTitle->setWordWrap(true);
	stPackRevealTitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stPackRevealTitle->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardTitleFont) stPackRevealTitle->setOverrideFont(loginCardTitleFont);
	else if(loginTitleFont) stPackRevealTitle->setOverrideFont(loginTitleFont);
	for(int i = 0; i < 3; ++i) {
		imgPackRevealArts[i] = env->addImage(irr::core::recti(0, 0, 120, 172), wPackRevealOverlay, -1, 0, true);
		imgPackRevealArts[i]->setScaleImage(true);
		stPackRevealNames[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wPackRevealOverlay);
		stPackRevealNames[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_UPPERLEFT);
		stPackRevealNames[i]->setWordWrap(true);
		stPackRevealNames[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardDescFont) stPackRevealNames[i]->setOverrideFont(loginCardDescFont);
	}
	btnPackRevealAccept = env->addButton(irr::core::recti(0, 0, 10, 10), wPackRevealOverlay, BUTTON_PACK_REVEAL_CLOSE, L"Aceptar");
	styleCyanBtn(btnPackRevealAccept);
	if(loginCardDescFont) btnPackRevealAccept->setOverrideFont(loginCardDescFont);
	btnStorePackPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wStorePacks, BUTTON_STORE_PACK_PREV, L"Anterior");
	stStorePackPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wStorePacks);
	stStorePackPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stStorePackPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnStorePackNext = env->addButton(irr::core::recti(0, 0, 10, 10), wStorePacks, BUTTON_STORE_PACK_NEXT, L"Siguiente");
	styleDarkBtn(btnStorePackPrev);
	styleDarkBtn(btnStorePackNext);
	if(loginCardDescFont) {
		btnStorePackPrev->setOverrideFont(loginCardDescFont);
		stStorePackPage->setOverrideFont(loginCardDescFont);
		btnStorePackNext->setOverrideFont(loginCardDescFont);
		for(int i = 0; i < 12; ++i) {
			if(btnPackCardBuy[i]) btnPackCardBuy[i]->setOverrideFont(loginCardDescFont);
			if(btnPackCardView[i]) btnPackCardView[i]->setOverrideFont(loginCardDescFont);
		}
	}

	// 4. Player Profile Hub (8 neon cards matching web profile hub)
	makeCanvas(wPlayerProfile);
	stProfileTitle = env->addStaticText(L"PERFIL DEL JUGADOR", irr::core::recti(0, 0, 10, 10), false, false, wPlayerProfile);
	stProfileTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stProfileTitle->setOverrideFont(loginTitleFont);
	stProfileSubtitle = env->addStaticText(L"Administra tu cuenta, avatares, tienda, buz\u00F3n, medallas, eventos y clanes.", irr::core::recti(0, 0, 10, 10), false, false, wPlayerProfile);
	stProfileSubtitle->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	btnProfileBack = env->addButton(irr::core::recti(0, 0, 10, 10), wPlayerProfile, BUTTON_PROFILE_BACK, L"Volver al Lobby");
	styleDarkBtn(btnProfileBack);
	{
		const char* hubIcons[7] = {
			"textures/shop.png", "textures/info_player.png", "textures/buzon.png", "textures/medals.png",
			"textures/avatars.png", "textures/events.png", "textures/clan.png"
		};
		const wchar_t* hubTitles[7] = {
			L"Tienda", L"Informaci\u00F3n Jugador", L"Buz\u00F3n", L"Medallas",
			L"Avatares", L"Eventos", L"Clanes"
		};
		const wchar_t* hubDescs[7] = {
			L"Compra Avatares, Potenciadores, VIP, Sobres y Cartas.",
			L"Consulta tu Nivel, EXP, StarShips, Cristales, Bonos y WinRate.",
			L"Reclama avatares, regalos, premios o aplica potenciadores.",
			L"Explora medallas legendarias de Modo Aventura y destaca una.",
			L"Administra tus avatares adquiridos y elige cu\u00E1l activar.",
			L"Rompecabezas mensuales, Top 10 del evento y canje de fichas.",
			L"\u00DAnete a un clan o funda el tuyo (Nv. 50+ y 350k SS)."
		};
		const wchar_t* hubBtns[7] = {
			L"Ir a la Tienda", L"Ver Informaci\u00F3n", L"Abrir Buz\u00F3n", L"Ver Medallas",
			L"Mis Avatares", L"Ver Eventos", L"Explorar Clanes"
		};
		const int hubIds[7] = {
			BUTTON_PROF_HUB_STORE, BUTTON_PROF_HUB_INFO, BUTTON_PROF_HUB_MAILBOX, BUTTON_PROF_HUB_MEDALS,
			BUTTON_PROF_HUB_AVATARS, BUTTON_PROF_HUB_EVENTS, BUTTON_PROF_HUB_CLANS
		};
		const irr::video::SColor hubColors[7] = {
			irr::video::SColor(255, 52, 211, 153), irr::video::SColor(255, 56, 189, 248),
			irr::video::SColor(255, 251, 191, 36), irr::video::SColor(255, 251, 191, 36),
			irr::video::SColor(255, 56, 189, 248), irr::video::SColor(255, 52, 211, 153),
			irr::video::SColor(255, 56, 189, 248)
		};
		bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, true);
		driver->setTextureCreationFlag(irr::video::ETCF_OPTIMIZED_FOR_QUALITY, true);
		for(int hi = 0; hi < 7; ++hi) {
			wProfileHubCards[hi] = makePanel(wPlayerProfile);
			imgProfileHubIcons[hi] = env->addImage(irr::core::recti(0, 0, 44, 44), wProfileHubCards[hi], -1, 0, true);
			imgProfileHubIcons[hi]->setScaleImage(true);
			imgProfileHubIcons[hi]->setUseAlphaChannel(true);
			if(auto hTex = driver->getTexture(hubIcons[hi]))
				imgProfileHubIcons[hi]->setImage(hTex);
			stProfileHubTitles[hi] = env->addStaticText(hubTitles[hi], irr::core::recti(0, 0, 10, 10), false, false, wProfileHubCards[hi]);
			stProfileHubTitles[hi]->setOverrideColor(hubColors[hi]);
			if(loginCardTitleFont) stProfileHubTitles[hi]->setOverrideFont(loginCardTitleFont);
			else if(loginUiFont) stProfileHubTitles[hi]->setOverrideFont(loginUiFont);
			stProfileHubDescs[hi] = env->addStaticText(hubDescs[hi], irr::core::recti(0, 0, 10, 10), false, true, wProfileHubCards[hi]);
			stProfileHubDescs[hi]->setWordWrap(true);
			stProfileHubDescs[hi]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			if(loginCardDescFont) stProfileHubDescs[hi]->setOverrideFont(loginCardDescFont);
			else if(loginDescFont) stProfileHubDescs[hi]->setOverrideFont(loginDescFont);
			btnProfileHubActions[hi] = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileHubCards[hi], hubIds[hi], hubBtns[hi]);
			styleDarkBtn(btnProfileHubActions[hi]);
			btnProfileHubActions[hi]->setOverrideColor(hubColors[hi]);
			if(loginCardDescFont) btnProfileHubActions[hi]->setOverrideFont(loginCardDescFont);
		}
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	}

	// 4a. Profile Info Sheet (Web-style 6-section layout)
	makeCanvas(wProfileInfo);
	stProfInfoTitle = env->addStaticText(L"INFORMACI\u00D3N DEL JUGADOR", irr::core::recti(0, 0, 10, 10), false, false, wProfileInfo);
	stProfInfoTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stProfInfoTitle->setOverrideFont(loginTitleFont);
	btnProfInfoBack = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileInfo, BUTTON_PROF_INFO_BACK, L"Volver a Perfil");
	styleDarkBtn(btnProfInfoBack);
	if(loginCardDescFont) btnProfInfoBack->setOverrideFont(loginCardDescFont);

	pnlProfInfoLeft = makePanel(wProfileInfo);
	imgProfInfoAvatar = env->addImage(irr::core::recti(0, 0, 10, 10), pnlProfInfoLeft);
	imgProfInfoAvatar->setScaleImage(true);
	imgProfInfoAvatar->setUseAlphaChannel(true);
	stProfInfoLeftText = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfInfoLeft);
	stProfInfoLeftText->setWordWrap(true);
	stProfInfoLeftText->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stProfInfoLeftText->setOverrideFont(loginCardDescFont);

	stProfLvlText = env->addStaticText(L"Nivel de Duelista: Nv. 1 / 300 (0%)", irr::core::recti(0, 0, 10, 10), false, true, pnlProfInfoLeft);
	stProfLvlText->setWordWrap(true);
	stProfLvlText->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
	if(loginCardDescFont) stProfLvlText->setOverrideFont(loginCardDescFont);
	stProfLvlTrack = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlProfInfoLeft, -1, true);
	stProfLvlTrack->setBackgroundColor(irr::video::SColor(220, 15, 23, 42));
	stProfLvlFill = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, stProfLvlTrack, -1, true);
	stProfLvlFill->setBackgroundColor(irr::video::SColor(255, 56, 189, 248));

	stProfCardsText = env->addStaticText(L"Colecci\u00F3n de Cartas: 0 / 0 (0%)", irr::core::recti(0, 0, 10, 10), false, true, pnlProfInfoLeft);
	stProfCardsText->setWordWrap(true);
	stProfCardsText->setOverrideColor(irr::video::SColor(255, 110, 231, 183));
	if(loginCardDescFont) stProfCardsText->setOverrideFont(loginCardDescFont);
	stProfCardsTrack = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlProfInfoLeft, -1, true);
	stProfCardsTrack->setBackgroundColor(irr::video::SColor(220, 15, 23, 42));
	stProfCardsFill = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, stProfCardsTrack, -1, true);
	stProfCardsFill->setBackgroundColor(irr::video::SColor(255, 52, 211, 153));

	pnlProfBonus = makePanel(wProfileInfo);
	stProfBonusTitle = env->addStaticText(L"TOTAL BONIFICACIONES ACTIVAS", irr::core::recti(0, 0, 10, 10), false, false, pnlProfBonus);
	stProfBonusTitle->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardTitleFont) stProfBonusTitle->setOverrideFont(loginCardTitleFont);
	{
		const irr::video::SColor bCols[3] = {
			irr::video::SColor(255, 147, 197, 253),
			irr::video::SColor(255, 110, 231, 183),
			irr::video::SColor(255, 252, 211, 77)
		};
		for(int bi = 0; bi < 3; ++bi) {
			stProfBonusVals[bi] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfBonus);
			stProfBonusVals[bi]->setWordWrap(true);
			stProfBonusVals[bi]->setOverrideColor(bCols[bi]);
			if(loginCardDescFont) stProfBonusVals[bi]->setOverrideFont(loginCardDescFont);
		}
	}

	pnlProfAvaBox = makePanel(wProfileInfo);
	stProfAvaTitle = env->addStaticText(L"DESGLOSE: AVATAR ACTIVO", irr::core::recti(0, 0, 10, 10), false, false, pnlProfAvaBox);
	stProfAvaTitle->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
	if(loginCardTitleFont) stProfAvaTitle->setOverrideFont(loginCardTitleFont);
	stProfAvaBody = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfAvaBox);
	stProfAvaBody->setWordWrap(true);
	stProfAvaBody->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stProfAvaBody->setOverrideFont(loginCardDescFont);

	pnlProfMedBox = makePanel(wProfileInfo);
	stProfMedTitle = env->addStaticText(L"MEDALLAS", irr::core::recti(0, 0, 10, 10), false, false, pnlProfMedBox);
	stProfMedTitle->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardTitleFont) stProfMedTitle->setOverrideFont(loginCardTitleFont);
	stProfMedBody = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfMedBox);
	stProfMedBody->setWordWrap(true);
	stProfMedBody->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stProfMedBody->setOverrideFont(loginCardDescFont);

	pnlProfClanBox = makePanel(wProfileInfo);
	stProfClanTitle = env->addStaticText(L"CLAN", irr::core::recti(0, 0, 10, 10), false, false, pnlProfClanBox);
	stProfClanTitle->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardTitleFont) stProfClanTitle->setOverrideFont(loginCardTitleFont);
	stProfClanBody = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfClanBox);
	stProfClanBody->setWordWrap(true);
	stProfClanBody->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stProfClanBody->setOverrideFont(loginCardDescFont);

	pnlProfVipBox = makePanel(wProfileInfo);
	stProfVipTitle = env->addStaticText(L"MEMBRES\u00CDA VIP", irr::core::recti(0, 0, 10, 10), false, false, pnlProfVipBox);
	stProfVipTitle->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
	if(loginCardTitleFont) stProfVipTitle->setOverrideFont(loginCardTitleFont);
	stProfVipBody = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfVipBox);
	stProfVipBody->setWordWrap(true);
	stProfVipBody->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stProfVipBody->setOverrideFont(loginCardDescFont);

	pnlProfDuelsBox = makePanel(wProfileInfo);
	stProfDuelsTitle = env->addStaticText(L"ESTAD\u00CDSTICAS DE DUELOS", irr::core::recti(0, 0, 10, 10), false, false, pnlProfDuelsBox);
	stProfDuelsTitle->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardTitleFont) stProfDuelsTitle->setOverrideFont(loginCardTitleFont);
	stProfDuelsBody = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlProfDuelsBox);
	stProfDuelsBody->setWordWrap(true);
	stProfDuelsBody->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stProfDuelsBody->setOverrideFont(loginCardDescFont);

	// 4b. Profile Medals (5x2 grid + pagination matching Mis Avatares)
	makeCanvas(wProfileMedals);
	stProfMedalsTitle = env->addStaticText(L"MEDALLAS LEGENDARIAS", irr::core::recti(0, 0, 10, 10), false, false, wProfileMedals);
	stProfMedalsTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stProfMedalsTitle->setOverrideFont(loginTitleFont);
	btnProfMedalsBack = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileMedals, BUTTON_PROF_MEDALS_BACK, L"Volver a Perfil");
	styleDarkBtn(btnProfMedalsBack);
	if(loginCardDescFont) btnProfMedalsBack->setOverrideFont(loginCardDescFont);

	for(int i = 0; i < 10; ++i) {
		wMedalCards[i] = makePanel(wProfileMedals);
		imgMedalIcons[i] = env->addImage(irr::core::recti(0, 0, 64, 64), wMedalCards[i], -1, 0, true);
		imgMedalIcons[i]->setScaleImage(true);
		imgMedalIcons[i]->setUseAlphaChannel(true);

		stMedalTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wMedalCards[i]);
		stMedalTitles[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardTitleFont) stMedalTitles[i]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stMedalTitles[i]->setOverrideFont(loginUiFont);

		stMedalStats[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wMedalCards[i]);
		stMedalStats[i]->setWordWrap(true);
		stMedalStats[i]->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
		if(loginCardDescFont) stMedalStats[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stMedalStats[i]->setOverrideFont(loginDescFont);

		stMedalOrigin[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wMedalCards[i]);
		stMedalOrigin[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stMedalOrigin[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stMedalOrigin[i]->setOverrideFont(loginDescFont);

		stMedalActiveBadge[i] = env->addStaticText(L"[DESTACADA]", irr::core::recti(0, 0, 10, 10), false, false, wMedalCards[i]);
		stMedalActiveBadge[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stMedalActiveBadge[i]->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		stMedalActiveBadge[i]->setBackgroundColor(irr::video::SColor(60, 52, 211, 153));
		stMedalActiveBadge[i]->setDrawBackground(true);
		if(loginCardDescFont) stMedalActiveBadge[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stMedalActiveBadge[i]->setOverrideFont(loginDescFont);

		btnMedalHighlight[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wMedalCards[i], BUTTON_MEDAL_HIGHLIGHT_0 + i, L"Destacar");
		styleDarkBtn(btnMedalHighlight[i]);
		btnMedalHighlight[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) btnMedalHighlight[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) btnMedalHighlight[i]->setOverrideFont(loginDescFont);
	}

	btnMedalsPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileMedals, BUTTON_MEDALS_PREV, L"Anterior");
	stMedalsPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wProfileMedals);
	stMedalsPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stMedalsPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnMedalsNext = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileMedals, BUTTON_MEDALS_NEXT, L"Siguiente");
	styleDarkBtn(btnMedalsPrev);
	styleDarkBtn(btnMedalsNext);
	if(loginCardDescFont) {
		btnMedalsPrev->setOverrideFont(loginCardDescFont);
		stMedalsPage->setOverrideFont(loginCardDescFont);
		btnMedalsNext->setOverrideFont(loginCardDescFont);
	}

	// 4c. Profile Avatars (5x2 grid + pagination)
	makeCanvas(wProfileAvatars);
	stProfileAvaTitle = env->addStaticText(L"MIS AVATARES", irr::core::recti(0, 0, 10, 10), false, false, wProfileAvatars);
	stProfileAvaTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stProfileAvaTitle->setOverrideFont(loginTitleFont);

	btnMyAvaHelp = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileAvatars, BUTTON_MY_AVA_HELP, L"?");
	styleDarkBtn(btnMyAvaHelp);
	if(loginCardTitleFont) btnMyAvaHelp->setOverrideFont(loginCardTitleFont);

	wMyAvaHelpModal = env->addWindow(irr::core::recti(0, 0, 10, 10), false, L"REGLAS DE ESCALAMIENTO PROGRESIVO");
	wMyAvaHelpModal->getCloseButton()->setVisible(false);
	wMyAvaHelpModal->setVisible(false);

	stMyAvaHelpText = env->addStaticText(
		L"Escalamiento Progresivo de Estad\u00EDsticas:\n\n"
		L"Para mantener un crecimiento equilibrado en tu avatar activo, las mejoras dependen entre s\u00ED:\n\n"
		L"\u2022 Equilibrio EXP \u2194 StarShips:\n"
		L"  La diferencia entre tu total de EXP y StarShips no puede superar el 30% (m\u00E1ximo 300% en cada una).\n\n"
		L"\u2022 Desbloqueo de Luck (Santo Grial):\n"
		L"  Cada 3% conjunto en ambas estad\u00EDsticas (EXP y StarShips) desbloquea 1% m\u00E1ximo de Luck (hasta 100% Luck).\n\n"
		L"Activa tu mejor avatar estrat\u00E9gicamente seg\u00FAn el modo de juego y aprovecha las bonificaciones en duelos y recompensas.",
		irr::core::recti(0, 0, 10, 10), false, true, wMyAvaHelpModal
	);
	stMyAvaHelpText->setWordWrap(true);
	stMyAvaHelpText->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginDescFont) stMyAvaHelpText->setOverrideFont(loginDescFont);

	btnMyAvaHelpClose = env->addButton(irr::core::recti(0, 0, 10, 10), wMyAvaHelpModal, BUTTON_MY_AVA_HELP_CLOSE, L"Entendido");
	styleDarkBtn(btnMyAvaHelpClose);
	if(loginCardTitleFont) btnMyAvaHelpClose->setOverrideFont(loginCardTitleFont);

	btnProfileAvatarsBack = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileAvatars, BUTTON_PROF_AVATARS_BACK, L"Volver a Perfil");
	styleDarkBtn(btnProfileAvatarsBack);

	stProfileAvaBanner = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wProfileAvatars);
	stProfileAvaBanner->setVisible(false);

	for(int i = 0; i < 10; ++i) {
		wMyAvaCards[i] = makePanel(wProfileAvatars);
		imgMyAvaIcons[i] = env->addImage(irr::core::recti(0, 0, 64, 64), wMyAvaCards[i], -1, 0, true);
		imgMyAvaIcons[i]->setScaleImage(true);
		imgMyAvaIcons[i]->setUseAlphaChannel(true);

		stMyAvaTitles[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wMyAvaCards[i]);
		stMyAvaTitles[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardTitleFont) stMyAvaTitles[i]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stMyAvaTitles[i]->setOverrideFont(loginUiFont);

		stMyAvaStats[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wMyAvaCards[i]);
		stMyAvaStats[i]->setWordWrap(true);
		stMyAvaStats[i]->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
		if(loginCardDescFont) stMyAvaStats[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stMyAvaStats[i]->setOverrideFont(loginDescFont);

		stMyAvaOrigin[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wMyAvaCards[i]);
		stMyAvaOrigin[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stMyAvaOrigin[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stMyAvaOrigin[i]->setOverrideFont(loginDescFont);

		stMyAvaActiveBadge[i] = env->addStaticText(L"[ACTIVO]", irr::core::recti(0, 0, 10, 10), false, false, wMyAvaCards[i]);
		stMyAvaActiveBadge[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stMyAvaActiveBadge[i]->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		stMyAvaActiveBadge[i]->setBackgroundColor(irr::video::SColor(60, 52, 211, 153));
		stMyAvaActiveBadge[i]->setDrawBackground(true);
		if(loginCardDescFont) stMyAvaActiveBadge[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) stMyAvaActiveBadge[i]->setOverrideFont(loginDescFont);

		btnMyAvaActivate[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wMyAvaCards[i], BUTTON_MY_AVA_ACTIVATE_0 + i, L"Activar");
		styleDarkBtn(btnMyAvaActivate[i]);
		btnMyAvaActivate[i]->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
		if(loginCardDescFont) btnMyAvaActivate[i]->setOverrideFont(loginCardDescFont);
		else if(loginDescFont) btnMyAvaActivate[i]->setOverrideFont(loginDescFont);
	}

	btnMyAvaPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileAvatars, BUTTON_MY_AVA_PREV, L"Anterior");
	stMyAvaPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wProfileAvatars);
	stMyAvaPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stMyAvaPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnMyAvaNext = env->addButton(irr::core::recti(0, 0, 10, 10), wProfileAvatars, BUTTON_MY_AVA_NEXT, L"Siguiente");
	styleDarkBtn(btnMyAvaPrev);
	styleDarkBtn(btnMyAvaNext);
	if(loginCardDescFont) {
		btnMyAvaPrev->setOverrideFont(loginCardDescFont);
		stMyAvaPage->setOverrideFont(loginCardDescFont);
		btnMyAvaNext->setOverrideFont(loginCardDescFont);
	}

	// 4c. Events Hub (2-card menu: Rompecabezas & Orbes de Esencia)
	makeCanvas(wEventsHub);
	stEventsHubTitle = env->addStaticText(L"EVENTOS DE ANI DIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wEventsHub);
	stEventsHubTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stEventsHubTitle->setOverrideFont(loginTitleFont);
	stEventsHubDesc = env->addStaticText(L"Participa en los eventos mensuales del servidor y consigue recompensas exclusivas.", irr::core::recti(0, 0, 10, 10), false, true, wEventsHub);
	stEventsHubDesc->setWordWrap(true);
	stEventsHubDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stEventsHubDesc->setOverrideFont(loginCardDescFont);
	btnEventsHubBack = env->addButton(irr::core::recti(0, 0, 10, 10), wEventsHub, BUTTON_EVENTS_HUB_BACK, L"Volver a Lobby");
	styleDarkBtn(btnEventsHubBack);
	if(loginCardDescFont) btnEventsHubBack->setOverrideFont(loginCardDescFont);
	{
		const char* evIcons[3] = { "textures/events.png", "textures/orbs/orb_luz.png", "textures/evento_reto_15.png" };
		const wchar_t* evTitles[3] = { L"Rompecabezas", L"Orbes de Esencia", L"Desaf\u00EDo 15 D\u00EDas" };
		const wchar_t* evDescs[3] = {
			L"Gana duelos NPC o PvP del 1 al 28 de cada mes para desbloquear las 20 piezas, reclama el Top 10 o canjea fichas al cierre.",
			L"Consigue Orbes Elementales al ganar duelos PvP o NPC e interc\u00E1mbialos por cartas al azar de su mismo atributo y rareza.",
			L"Completa duelos diarios contra NPCs y PvP del 1 al 28 de cada mes para reclamar StarShips, Orbes, Cartas y Pase VIP."
		};
		const wchar_t* evBtns[3] = { L"Abrir Rompecabezas", L"Abrir Orbes de Esencia", L"Abrir Desaf\u00EDo 15 D\u00EDas" };
		const int evIds[3] = { BUTTON_EVENTS_HUB_PUZZLE, BUTTON_EVENTS_HUB_ORBS, BUTTON_EVENTS_HUB_ATTENDANCE };
		const irr::video::SColor evColors[3] = { irr::video::SColor(255, 52, 211, 153), irr::video::SColor(255, 192, 132, 252), irr::video::SColor(255, 250, 204, 21) };
		bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
		for(int i = 0; i < 3; ++i) {
			wEventsHubCard[i] = makePanel(wEventsHub);
			imgEventsHubIcon[i] = env->addImage(irr::core::recti(0, 0, 64, 64), wEventsHubCard[i], -1, 0, true);
			imgEventsHubIcon[i]->setScaleImage(true);
			imgEventsHubIcon[i]->setUseAlphaChannel(true);
			if(auto t = driver->getTexture(evIcons[i])) imgEventsHubIcon[i]->setImage(t);

			stEventsHubCardTitle[i] = env->addStaticText(evTitles[i], irr::core::recti(0, 0, 10, 10), false, false, wEventsHubCard[i]);
			stEventsHubCardTitle[i]->setOverrideColor(evColors[i]);
			if(loginCardTitleFont) stEventsHubCardTitle[i]->setOverrideFont(loginCardTitleFont);
			else if(loginUiFont) stEventsHubCardTitle[i]->setOverrideFont(loginUiFont);

			stEventsHubCardDesc[i] = env->addStaticText(evDescs[i], irr::core::recti(0, 0, 10, 10), false, true, wEventsHubCard[i]);
			stEventsHubCardDesc[i]->setWordWrap(true);
			stEventsHubCardDesc[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			if(loginCardDescFont) stEventsHubCardDesc[i]->setOverrideFont(loginCardDescFont);
			else if(loginDescFont) stEventsHubCardDesc[i]->setOverrideFont(loginDescFont);

			btnEventsHubCardAction[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wEventsHubCard[i], evIds[i], evBtns[i]);
			styleDarkBtn(btnEventsHubCardAction[i]);
			btnEventsHubCardAction[i]->setImage(nullptr);
			btnEventsHubCardAction[i]->setPressedImage(nullptr);
			btnEventsHubCardAction[i]->setDrawBorder(true);
			btnEventsHubCardAction[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			if(loginCardDescFont) btnEventsHubCardAction[i]->setOverrideFont(loginCardDescFont);
		}
		driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	}

	// 4f. Desafío de 15 Días (Attendance Event Screen)
	makeCanvas(wAttendanceEvent);
	stAttendanceTitle = env->addStaticText(L"DESAF\u00EDO DE 15 D\u00CDAS", irr::core::recti(0, 0, 10, 10), false, false, wAttendanceEvent);
	stAttendanceTitle->setOverrideColor(irr::video::SColor(255, 241, 245, 249));
	if(loginTitleFont) stAttendanceTitle->setOverrideFont(loginTitleFont);
	stAttendanceDesc = env->addStaticText(L"Completa los duelos diarios contra NPCs y PvP del 1 al 28 de cada mes.", irr::core::recti(0, 0, 10, 10), false, true, wAttendanceEvent);
	stAttendanceDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginDescFont) stAttendanceDesc->setOverrideFont(loginDescFont);
	stAttendanceStatus = env->addStaticText(L"Cargando...", irr::core::recti(0, 0, 10, 10), false, false, wAttendanceEvent);
	stAttendanceStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardDescFont) stAttendanceStatus->setOverrideFont(loginCardDescFont);
	btnAttendanceBack = env->addButton(irr::core::recti(0, 0, 10, 10), wAttendanceEvent, BUTTON_ATTENDANCE_BACK, L"Volver a Eventos");
	btnAttendanceHelp = env->addButton(irr::core::recti(0, 0, 10, 10), wAttendanceEvent, BUTTON_ATTENDANCE_HELP, L"?");
	styleDarkBtn(btnAttendanceHelp);
	if(loginCardDescFont) btnAttendanceHelp->setOverrideFont(loginCardDescFont);
	styleDarkBtn(btnAttendanceBack);
	if(loginCardDescFont) btnAttendanceBack->setOverrideFont(loginCardDescFont);
	for(int i = 0; i < 15; ++i) {
		wAttendanceDayCard[i] = makePanel(wAttendanceEvent);
		stAttendanceDayNum[i] = env->addStaticText(epro::format(L"D\u00CDA {}", i + 1).c_str(), irr::core::recti(0, 0, 10, 10), false, false, wAttendanceDayCard[i]);
		stAttendanceDayNum[i]->setOverrideColor(irr::video::SColor(255, 250, 204, 21));
		if(loginCardDescFont) stAttendanceDayNum[i]->setOverrideFont(loginCardDescFont);
		imgAttendanceDayIcon[i] = env->addImage(irr::core::recti(0, 0, 48, 48), wAttendanceDayCard[i], -1, 0, true);
		imgAttendanceDayIcon[i]->setScaleImage(true);
		imgAttendanceDayIcon[i]->setUseAlphaChannel(true);
		stAttendanceDayReward[i] = env->addStaticText(L"...", irr::core::recti(0, 0, 10, 10), false, true, wAttendanceDayCard[i]);
		stAttendanceDayReward[i]->setWordWrap(true);
		stAttendanceDayReward[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stAttendanceDayReward[i]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stAttendanceDayReward[i]->setOverrideFont(loginCardDescFont);
		stAttendanceDayReq[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wAttendanceDayCard[i]);
		stAttendanceDayReq[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stAttendanceDayReq[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stAttendanceDayReq[i]->setOverrideFont(loginCardDescFont);
		btnAttendanceDayClaim[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wAttendanceDayCard[i], BUTTON_ATTENDANCE_CLAIM_0 + i, L"Bloqueado");
		styleDarkBtn(btnAttendanceDayClaim[i]);
		if(loginCardDescFont) btnAttendanceDayClaim[i]->setOverrideFont(loginCardDescFont);
	}

	// 4e. Orbes de Esencia Screen
	makeCanvas(wOrbsEvent);
	stOrbsTitle = env->addStaticText(L"ORBES DE ESENCIA ELEMENTAL", irr::core::recti(0, 0, 10, 10), false, false, wOrbsEvent);
	stOrbsTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stOrbsTitle->setOverrideFont(loginTitleFont);
	stOrbsDesc = env->addStaticText(L"Gana duelos PvP o NPC para conseguir orbes e intercambiarlos por cartas de su atributo y rareza.", irr::core::recti(0, 0, 10, 10), false, true, wOrbsEvent);
	stOrbsDesc->setWordWrap(true);
	stOrbsDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stOrbsDesc->setOverrideFont(loginCardDescFont);
	stOrbsStatus = env->addStaticText(L"Estado: ...", irr::core::recti(0, 0, 10, 10), false, false, wOrbsEvent);
	stOrbsStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	if(loginCardDescFont) stOrbsStatus->setOverrideFont(loginCardDescFont);
	btnOrbsBack = env->addButton(irr::core::recti(0, 0, 10, 10), wOrbsEvent, BUTTON_ORBS_BACK, L"Volver a Eventos");
	styleDarkBtn(btnOrbsBack);
	if(loginCardDescFont) btnOrbsBack->setOverrideFont(loginCardDescFont);
	{
		const char* orbFiles[9] = {
			"textures/orbs/orb_oscuridad.png", "textures/orbs/orb_luz.png", "textures/orbs/orb_tierra.png",
			"textures/orbs/orb_agua.png", "textures/orbs/orb_fuego.png", "textures/orbs/orb_viento.png",
			"textures/orbs/orb_divino.png", "textures/orbs/orb_magia.png", "textures/orbs/orb_trampa.png"
		};
		const wchar_t* orbNames[9] = {
			L"OSCURIDAD", L"LUZ", L"TIERRA", L"AGUA", L"FUEGO", L"VIENTO", L"DIVINO", L"MAGIA", L"TRAMPA"
		};
		for(int i = 0; i < 9; ++i) {
			wOrbCards[i] = makePanel(wOrbsEvent);
			imgOrbIcons[i] = env->addImage(irr::core::recti(0, 0, 48, 48), wOrbCards[i], -1, 0, true);
			imgOrbIcons[i]->setScaleImage(true);
			imgOrbIcons[i]->setUseAlphaChannel(true);
			if(auto ot = driver->getTexture(orbFiles[i])) imgOrbIcons[i]->setImage(ot);
			stOrbNames[i] = env->addStaticText(orbNames[i], irr::core::recti(0, 0, 10, 10), false, false, wOrbCards[i]);
			stOrbNames[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			stOrbNames[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
			if(loginCardTitleFont) stOrbNames[i]->setOverrideFont(loginCardTitleFont);
			stOrbCounts[i] = env->addStaticText(L"0 Orbes", irr::core::recti(0, 0, 10, 10), false, false, wOrbCards[i]);
			stOrbCounts[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			stOrbCounts[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			if(loginCardDescFont) stOrbCounts[i]->setOverrideFont(loginCardDescFont);
			btnOrbSelect[i] = env->addButton(irr::core::recti(0, 0, 10, 10), wOrbCards[i], BUTTON_ORBS_ATTR_0 + i, L"Elegir");
			styleDarkBtn(btnOrbSelect[i]);
			if(loginCardDescFont) btnOrbSelect[i]->setOverrideFont(loginCardDescFont);
		}
		pnlOrbsRight = makePanel(wOrbsEvent);
		stOrbsSelInfo = env->addStaticText(L"Atributo: OSCURIDAD\nRareza: Com\u00FAn (10 Orbes)", irr::core::recti(0, 0, 10, 10), false, true, pnlOrbsRight);
		stOrbsSelInfo->setWordWrap(true);
		stOrbsSelInfo->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stOrbsSelInfo->setOverrideFont(loginCardDescFont);
		const wchar_t* rarLabels[5] = { L"Com\u00FAn (10)", L"Rara (25)", L"Super Rara (60)", L"Ultra Rara (120)", L"Secreta (250)" };
		for(int r = 0; r < 5; ++r) {
			btnOrbRarities[r] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlOrbsRight, BUTTON_ORBS_RAR_0 + r, rarLabels[r]);
			styleDarkBtn(btnOrbRarities[r]);
			if(loginCardDescFont) btnOrbRarities[r]->setOverrideFont(loginCardDescFont);
		}
		btnOrbsExchange = env->addButton(irr::core::recti(0, 0, 10, 10), pnlOrbsRight, BUTTON_ORBS_EXCHANGE, L"Intercambiar Orbes");
		styleCyanBtn(btnOrbsExchange);
		if(loginCardDescFont) btnOrbsExchange->setOverrideFont(loginCardDescFont);
		imgOrbRewardCard = env->addImage(irr::core::recti(0, 0, 64, 92), pnlOrbsRight, -1, 0, true);
		imgOrbRewardCard->setScaleImage(true);
		imgOrbRewardCard->setVisible(false);
		stOrbRewardInfo = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlOrbsRight);
		stOrbRewardInfo->setWordWrap(true);
		stOrbRewardInfo->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		if(loginCardDescFont) stOrbRewardInfo->setOverrideFont(loginCardDescFont);
	}

	// 4d. Events / Dedicated Rompecabezas
	makeCanvas(wEventsMenu);
	stEventsMenuTitle = env->addStaticText(L"EVENTOS ESPECIALES ANI DIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wEventsMenu);
	stEventsMenuTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stEventsMenuTitle->setOverrideFont(loginTitleFont);

	stEventsMenuDesc = env->addStaticText(L"Colecciona las piezas del rompecabezas para reclamar premios y puestos en el Top 10.", irr::core::recti(0, 0, 10, 10), false, false, wEventsMenu);
	stEventsMenuDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stEventsMenuDesc->setOverrideFont(loginCardDescFont);

	stEventsSelectLabel = env->addStaticText(L"Evento:", irr::core::recti(0, 0, 10, 10), false, false, wEventsMenu);
	stEventsSelectLabel->setOverrideColor(irr::video::SColor(255, 203, 213, 225));
	if(loginCardDescFont) stEventsSelectLabel->setOverrideFont(loginCardDescFont);

	cbEventsSelect = env->addComboBox(irr::core::recti(0, 0, 10, 10), wEventsMenu, COMBOBOX_EVENTS_SELECT);

	stEventsStatusBadge = env->addStaticText(L"ACTIVO", irr::core::recti(0, 0, 10, 10), false, false, wEventsMenu);
	stEventsStatusBadge->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stEventsStatusBadge->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	stEventsStatusBadge->setBackgroundColor(irr::video::SColor(200, 6, 78, 59));
	if(loginCardDescFont) stEventsStatusBadge->setOverrideFont(loginCardDescFont);

	stEventsDates = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wEventsMenu);
	stEventsDates->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stEventsDates->setOverrideFont(loginCardDescFont);

	btnEventsBack = env->addButton(irr::core::recti(0, 0, 10, 10), wEventsMenu, BUTTON_EVENTS_BACK, L"Volver a Eventos");
	styleDarkBtn(btnEventsBack);
	if(loginCardDescFont) btnEventsBack->setOverrideFont(loginCardDescFont);

	// Left: Puzzle Board
	pnlEventsLeft = makePanel(wEventsMenu);
	stEventsPuzzleTitle = env->addStaticText(L"Rompecabezas", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsLeft);
	stEventsPuzzleTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardTitleFont) stEventsPuzzleTitle->setOverrideFont(loginCardTitleFont);

	stEventsProgress = env->addStaticText(L"0 / 20 piezas \u00FAnicas \u2022 Total fichas: 0", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsLeft);
	stEventsProgress->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	stEventsProgress->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) stEventsProgress->setOverrideFont(loginCardDescFont);

	pnlPuzzleBoardWrap = makePanel(pnlEventsLeft);
	pnlPuzzleBoardWrap->setBackgroundColor(irr::video::SColor(255, 6, 9, 19));
	for(int i = 0; i < 20; ++i) {
		pnlPieceCells[i] = makePanel(pnlPuzzleBoardWrap);
		pnlPieceCells[i]->setBackgroundColor(irr::video::SColor(255, 9, 13, 22));
		imgPuzzleCells[i] = env->addImage(irr::core::recti(0, 0, 32, 32), pnlPieceCells[i], -1, 0, true);
		imgPuzzleCells[i]->setScaleImage(true);
		imgPuzzleCells[i]->setUseAlphaChannel(true);

		stPieceNums[i] = env->addStaticText(epro::format(L"#{}", i + 1).c_str(), irr::core::recti(0, 0, 10, 10), false, false, pnlPieceCells[i]);
		stPieceNums[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stPieceNums[i]->setOverrideColor(irr::video::SColor(255, 203, 213, 225));
		stPieceNums[i]->setBackgroundColor(irr::video::SColor(200, 20, 25, 35));
		if(loginLogTimeFont) stPieceNums[i]->setOverrideFont(loginLogTimeFont);

		stPieceQtys[i] = env->addStaticText(L"x1", irr::core::recti(0, 0, 10, 10), false, false, pnlPieceCells[i]);
		stPieceQtys[i]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stPieceQtys[i]->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
		stPieceQtys[i]->setBackgroundColor(irr::video::SColor(230, 124, 58, 237));
		stPieceQtys[i]->setVisible(false);
		if(loginLogTimeFont) stPieceQtys[i]->setOverrideFont(loginLogTimeFont);
	}

	btnEventsClaimTop = env->addButton(irr::core::recti(0, 0, 10, 10), pnlEventsLeft, BUTTON_EVENTS_CLAIM_TOP, L"Reclamar Puesto Top 10");
	btnEventsExchange = env->addButton(irr::core::recti(0, 0, 10, 10), pnlEventsLeft, BUTTON_EVENTS_EXCHANGE, L"Intercambiar Fichas Restantes (100 SS c/u)");
	styleDarkBtn(btnEventsClaimTop);
	styleDarkBtn(btnEventsExchange);
	btnEventsClaimTop->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	btnEventsExchange->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) {
		btnEventsClaimTop->setOverrideFont(loginCardDescFont);
		btnEventsExchange->setOverrideFont(loginCardDescFont);
	}

	stEventsHint = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlEventsLeft);
	stEventsHint->setWordWrap(true);
	stEventsHint->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stEventsHint->setOverrideFont(loginCardDescFont);

	// Right: Top 10
	pnlEventsRight = makePanel(wEventsMenu);
	stEventsTopTitle = env->addStaticText(L"Top 10 Posiciones y Premios", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
	stEventsTopTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardTitleFont) stEventsTopTitle->setOverrideFont(loginCardTitleFont);

	stTop10HeaderPos = env->addStaticText(L"#", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
	stTop10HeaderPrize = env->addStaticText(L"PREMIO", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
	stTop10HeaderUser = env->addStaticText(L"JUGADOR", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
	for(auto* h : { stTop10HeaderPos, stTop10HeaderPrize, stTop10HeaderUser }) {
		h->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) h->setOverrideFont(loginCardDescFont);
	}

	for(int r = 0; r < 10; ++r) {
		stTop10RowPos[r] = env->addStaticText(epro::format(L"#{}", r + 1).c_str(), irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
		stTop10RowPos[r]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		stTop10RowPrize[r] = env->addStaticText(L"—", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
		stTop10RowPrize[r]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		stTop10RowUser[r] = env->addStaticText(L"Disponible", irr::core::recti(0, 0, 10, 10), false, false, pnlEventsRight);
		stTop10RowUser[r]->setOverrideColor(irr::video::SColor(255, 100, 116, 139));
		if(loginCardDescFont) {
			stTop10RowPos[r]->setOverrideFont(loginCardDescFont);
			stTop10RowPrize[r]->setOverrideFont(loginCardDescFont);
			stTop10RowUser[r]->setOverrideFont(loginCardDescFont);
		}
	}

	// 4e. Clans (Full-screen table canvas with pagination matching web reference)
	makeCanvas(wClansMenu);
	stClansTitle = env->addStaticText(L"CLANES DE ANI DIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wClansMenu);
	stClansTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stClansTitle->setOverrideFont(loginTitleFont);

	stClansDesc = env->addStaticText(L"M\u00E1ximo 30 miembros por clan. Gana EXP de clan derrotando a jugadores con clan en PvP Online.", irr::core::recti(0, 0, 10, 10), false, true, wClansMenu);
	stClansDesc->setWordWrap(true);
	stClansDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginDescFont) stClansDesc->setOverrideFont(loginDescFont);

	btnClanMyClan = env->addButton(irr::core::recti(0, 0, 10, 10), wClansMenu, BUTTON_CLAN_MY_CLAN, L"Mi Clan");
	btnClanCreateOpen = env->addButton(irr::core::recti(0, 0, 10, 10), wClansMenu, BUTTON_CLAN_CREATE_OPEN, L"Crear Clan");
	btnClansBack = env->addButton(irr::core::recti(0, 0, 10, 10), wClansMenu, BUTTON_CLAN_BACK, L"Volver a Perfil");
	stylePurpBtn(btnClanMyClan);
	styleCyanBtn(btnClanCreateOpen);
	styleDarkBtn(btnClansBack);
	if(loginCardDescFont) {
		btnClanMyClan->setOverrideFont(loginCardDescFont);
		btnClanCreateOpen->setOverrideFont(loginCardDescFont);
		btnClansBack->setOverrideFont(loginCardDescFont);
	}

	ebClanSearch = env->addEditBox(L"", irr::core::recti(0, 0, 10, 10), true, wClansMenu);
	ebClanSearch->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
	btnClanSearch = env->addButton(irr::core::recti(0, 0, 10, 10), wClansMenu, BUTTON_CLAN_SEARCH, L"Buscar");
	styleDarkBtn(btnClanSearch);
	if(loginCardDescFont) btnClanSearch->setOverrideFont(loginCardDescFont);

	pnlClansTable = makePanel(wClansMenu);

	thClanColClan = env->addStaticText(L"CLAN", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	thClanColDuels = env->addStaticText(L"DUELOS CLAN", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	thClanColLevel = env->addStaticText(L"NIVEL / EXP", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	thClanColMembers = env->addStaticText(L"MIEMBROS", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	thClanColMinLevel = env->addStaticText(L"NIVEL M\u00CDN.", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	thClanColBonus = env->addStaticText(L"BONOS", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	thClanColActions = env->addStaticText(L"ACCIONES", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
	for(auto* th : { thClanColClan, thClanColDuels, thClanColLevel, thClanColMembers, thClanColMinLevel, thClanColBonus, thClanColActions }) {
		th->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) th->setOverrideFont(loginCardDescFont);
	}

	for(int r = 0; r < 6; ++r) {
		stClanRowName[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlClansTable);
		stClanRowName[r]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardTitleFont) stClanRowName[r]->setOverrideFont(loginCardTitleFont);
		else if(loginUiFont) stClanRowName[r]->setOverrideFont(loginUiFont);

		stClanRowDuels[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlClansTable);
		stClanRowDuels[r]->setOverrideColor(irr::video::SColor(255, 250, 204, 21));
		if(loginCardDescFont) stClanRowDuels[r]->setOverrideFont(loginCardDescFont);

		stClanRowLevel[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlClansTable);
		stClanRowLevel[r]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stClanRowLevel[r]->setOverrideFont(loginCardDescFont);

		stClanRowMembers[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
		stClanRowMembers[r]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stClanRowMembers[r]->setOverrideFont(loginCardDescFont);

		stClanRowMinLevel[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
		stClanRowMinLevel[r]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stClanRowMinLevel[r]->setOverrideFont(loginCardDescFont);

		stClanRowBonus[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClansTable);
		stClanRowBonus[r]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) stClanRowBonus[r]->setOverrideFont(loginCardDescFont);

		btnClanRowView[r] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlClansTable, BUTTON_CLAN_ROW_VIEW_0 + r, L"Ver Clan");
		stylePurpBtn(btnClanRowView[r]);
		if(loginCardDescFont) btnClanRowView[r]->setOverrideFont(loginCardDescFont);

		btnClanRowReq[r] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlClansTable, BUTTON_CLAN_ROW_REQ_0 + r, L"Solicitar");
		styleCyanBtn(btnClanRowReq[r]);
		if(loginCardDescFont) btnClanRowReq[r]->setOverrideFont(loginCardDescFont);
	}

	stClansTotal = env->addStaticText(L"Total: 0 clanes", irr::core::recti(0, 0, 10, 10), false, false, wClansMenu);
	stClansTotal->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stClansTotal->setOverrideFont(loginCardDescFont);

	btnClansPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wClansMenu, BUTTON_CLAN_PREV_PAGE, L"Anterior");
	stClansPage = env->addStaticText(L"P\u00E1gina 1 de 1", irr::core::recti(0, 0, 10, 10), false, false, wClansMenu);
	stClansPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stClansPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnClansNext = env->addButton(irr::core::recti(0, 0, 10, 10), wClansMenu, BUTTON_CLAN_NEXT_PAGE, L"Siguiente");
	styleDarkBtn(btnClansPrev);
	styleDarkBtn(btnClansNext);
	if(loginCardDescFont) {
		btnClansPrev->setOverrideFont(loginCardDescFont);
		stClansPage->setOverrideFont(loginCardDescFont);
		btnClansNext->setOverrideFont(loginCardDescFont);
	}

	// Modal Crear Clan
	pnlClanCreate = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, wClansMenu, -1, true);
	pnlClanCreate->setBackgroundColor(irr::video::SColor(245, 10, 15, 28));
	pnlClanCreate->setVisible(false);
	env->addStaticText(L"CREAR CLAN (Requiere Nv. 50+ y 100,000 SS)", irr::core::recti(20, 14, 420, 38), false, false, pnlClanCreate)->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	env->addStaticText(L"Nombre del Clan:", irr::core::recti(20, 48, 420, 68), false, false, pnlClanCreate)->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	ebClanCreateName = env->addEditBox(L"", irr::core::recti(20, 70, 420, 100), true, pnlClanCreate);
	env->addStaticText(L"Descripci\u00F3n:", irr::core::recti(20, 110, 420, 130), false, false, pnlClanCreate)->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	ebClanCreateDesc = env->addEditBox(L"", irr::core::recti(20, 132, 420, 162), true, pnlClanCreate);
	env->addStaticText(L"Nivel M\u00EDnimo de Ingreso (1-300):", irr::core::recti(20, 172, 420, 192), false, false, pnlClanCreate)->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	ebClanCreateMinLvl = env->addEditBox(L"1", irr::core::recti(20, 194, 420, 224), true, pnlClanCreate);
	btnClanCreateSubmit = env->addButton(irr::core::recti(20, 240, 210, 276), pnlClanCreate, BUTTON_CLAN_CREATE_SUBMIT, L"Crear Clan");
	btnClanCreateCancel = env->addButton(irr::core::recti(230, 240, 420, 276), pnlClanCreate, BUTTON_CLAN_CREATE_CANCEL, L"Cancelar");
	styleCyanBtn(btnClanCreateSubmit);
	styleDarkBtn(btnClanCreateCancel);

	// 4e-bis. Clan Detail (Dedicated screen matching Image 2 web reference)
	makeCanvas(wClanDetail);
	stClanDetailTitle = env->addStaticText(L"CLAN: ANIDIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wClanDetail);
	stClanDetailTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stClanDetailTitle->setOverrideFont(loginTitleFont);

	stClanDetailDesc = env->addStaticText(L"Gestiona tu clan, miembros, solicitudes y bonificaciones.", irr::core::recti(0, 0, 10, 10), false, false, wClanDetail);
	stClanDetailDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stClanDetailDesc->setOverrideFont(loginCardDescFont);

	btnClanDetailLeave = env->addButton(irr::core::recti(0, 0, 10, 10), wClanDetail, BUTTON_CLAN_DETAIL_LEAVE, L"Abandonar Clan");
	btnClanDetailRequest = env->addButton(irr::core::recti(0, 0, 10, 10), wClanDetail, BUTTON_CLAN_DETAIL_REQUEST, L"Solicitar Unirse");
	btnClanDetailBack = env->addButton(irr::core::recti(0, 0, 10, 10), wClanDetail, BUTTON_CLAN_DETAIL_BACK, L"Lista de Clanes");
	styleDarkBtn(btnClanDetailLeave);
	styleCyanBtn(btnClanDetailRequest);
	styleDarkBtn(btnClanDetailBack);
	if(loginCardDescFont) {
		btnClanDetailLeave->setOverrideFont(loginCardDescFont);
		btnClanDetailRequest->setOverrideFont(loginCardDescFont);
		btnClanDetailBack->setOverrideFont(loginCardDescFont);
	}

	// Summary Card
	pnlClanSummary = makePanel(wClanDetail);
	stClanDetailName = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanSummary);
	stClanDetailName->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardTitleFont) stClanDetailName->setOverrideFont(loginCardTitleFont);

	stClanDetailBadges = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanSummary);
	stClanDetailBadges->setTextAlignment(irr::gui::EGUIA_LOWERRIGHT, irr::gui::EGUIA_CENTER);
	stClanDetailBadges->setOverrideColor(irr::video::SColor(255, 110, 231, 183));
	if(loginCardDescFont) stClanDetailBadges->setOverrideFont(loginCardDescFont);

	stClanDetailSummary = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlClanSummary);
	stClanDetailSummary->setWordWrap(true);
	stClanDetailSummary->setOverrideColor(irr::video::SColor(255, 203, 213, 225));
	if(loginCardDescFont) stClanDetailSummary->setOverrideFont(loginCardDescFont);

	stClanDetailBonuses = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanSummary);
	stClanDetailBonuses->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardDescFont) stClanDetailBonuses->setOverrideFont(loginCardDescFont);

	stClanDetailExpInfo = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanSummary);
	stClanDetailExpInfo->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stClanDetailExpInfo->setOverrideFont(loginCardDescFont);

	// Requests Card
	pnlClanRequestsTable = makePanel(wClanDetail);
	stClanRequestsTitle = env->addStaticText(L"Solicitudes de Ingreso Pendientes", irr::core::recti(0, 0, 10, 10), false, false, pnlClanRequestsTable);
	stClanRequestsTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardTitleFont) stClanRequestsTitle->setOverrideFont(loginCardTitleFont);

	stClanNoRequests = env->addStaticText(L"No hay solicitudes pendientes.", irr::core::recti(0, 0, 10, 10), false, false, pnlClanRequestsTable);
	stClanNoRequests->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stClanNoRequests->setOverrideFont(loginCardDescFont);

	for(int i = 0; i < 4; ++i) {
		stClanReqUser[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanRequestsTable);
		stClanReqUser[i]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stClanReqUser[i]->setOverrideFont(loginCardDescFont);

		btnClanReqAccept[i] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlClanRequestsTable, BUTTON_CLAN_REQ_ACCEPT_0 + i, L"Aceptar");
		styleEmerBtn(btnClanReqAccept[i]);
		if(loginCardDescFont) btnClanReqAccept[i]->setOverrideFont(loginCardDescFont);

		btnClanReqReject[i] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlClanRequestsTable, BUTTON_CLAN_REQ_REJECT_0 + i, L"Rechazar");
		styleDarkBtn(btnClanReqReject[i]);
		if(loginCardDescFont) btnClanReqReject[i]->setOverrideFont(loginCardDescFont);
	}

	// Members Card
	pnlClanMembersTable = makePanel(wClanDetail);
	stClanMembersTitle = env->addStaticText(L"Miembros del Clan", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	stClanMembersTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardTitleFont) stClanMembersTitle->setOverrideFont(loginCardTitleFont);

	thClanMemUser = env->addStaticText(L"DUELISTA", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	thClanMemRole = env->addStaticText(L"ROL", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	thClanMemLevel = env->addStaticText(L"NIVEL", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	thClanMemExp = env->addStaticText(L"EXP APORTADA", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	thClanMemDate = env->addStaticText(L"FECHA INGRESO", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	thClanMemAction = env->addStaticText(L"GESTI\u00D3N", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
	for(auto* th : { thClanMemUser, thClanMemRole, thClanMemLevel, thClanMemExp, thClanMemDate, thClanMemAction }) {
		th->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) th->setOverrideFont(loginCardDescFont);
	}

	for(int i = 0; i < 6; ++i) {
		stClanMemUser[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
		stClanMemUser[i]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardDescFont) stClanMemUser[i]->setOverrideFont(loginCardDescFont);

		stClanMemRole[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
		stClanMemRole[i]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		if(loginCardDescFont) stClanMemRole[i]->setOverrideFont(loginCardDescFont);

		stClanMemLevel[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
		stClanMemLevel[i]->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		if(loginCardDescFont) stClanMemLevel[i]->setOverrideFont(loginCardDescFont);

		stClanMemExp[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
		stClanMemExp[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) stClanMemExp[i]->setOverrideFont(loginCardDescFont);

		stClanMemDate[i] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlClanMembersTable);
		stClanMemDate[i]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stClanMemDate[i]->setOverrideFont(loginCardDescFont);

		btnClanMemKick[i] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlClanMembersTable, BUTTON_CLAN_MEM_KICK_0 + i, L"Expulsar");
		styleDarkBtn(btnClanMemKick[i]);
		if(loginCardDescFont) btnClanMemKick[i]->setOverrideFont(loginCardDescFont);
	}

	stClanMemTotal = env->addStaticText(L"Total: 0 miembros", irr::core::recti(0, 0, 10, 10), false, false, wClanDetail);
	stClanMemTotal->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stClanMemTotal->setOverrideFont(loginCardDescFont);

	btnClanMemPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wClanDetail, BUTTON_CLAN_MEMBERS_PREV, L"Anterior");
	stClanMemPage = env->addStaticText(L"P\u00E1gina 1 de 1", irr::core::recti(0, 0, 10, 10), false, false, wClanDetail);
	stClanMemPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stClanMemPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnClanMemNext = env->addButton(irr::core::recti(0, 0, 10, 10), wClanDetail, BUTTON_CLAN_MEMBERS_NEXT, L"Siguiente");
	styleDarkBtn(btnClanMemPrev);
	styleDarkBtn(btnClanMemNext);
	if(loginCardDescFont) {
		btnClanMemPrev->setOverrideFont(loginCardDescFont);
		stClanMemPage->setOverrideFont(loginCardDescFont);
		btnClanMemNext->setOverrideFont(loginCardDescFont);
	}

	// 5. Mailbox (Modern Table with Pagination matching web reference)
	makeCanvas(wMailbox);
	stMailboxTitle = env->addStaticText(L"BUZ\u00D3N DE RECOMPENSAS Y COMPRAS", irr::core::recti(0, 0, 10, 10), false, false, wMailbox);
	stMailboxTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stMailboxTitle->setOverrideFont(loginTitleFont);

	stMailboxDesc = env->addStaticText(L"Reclama tus avatares o aplica tus potenciadores directamente a tu avatar activo.", irr::core::recti(0, 0, 10, 10), false, true, wMailbox);
	stMailboxDesc->setWordWrap(true);
	stMailboxDesc->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stMailboxDesc->setOverrideFont(loginCardDescFont);

	btnMailboxBack = env->addButton(irr::core::recti(0, 0, 10, 10), wMailbox, BUTTON_MAILBOX_BACK, L"Volver a Perfil");
	styleDarkBtn(btnMailboxBack);
	if(loginCardDescFont) btnMailboxBack->setOverrideFont(loginCardDescFont);

	auto makeHelpBtn = [&](irr::gui::IGUIElement* parent, irr::s32 id) -> irr::gui::IGUIButton* {
		auto* b = env->addButton(irr::core::recti(0, 0, 10, 10), parent, id, L"?");
		styleDarkBtn(b);
		if(loginCardTitleFont) b->setOverrideFont(loginCardTitleFont);
		return b;
	};
	btnStoreHubHelp = makeHelpBtn(wStoreMenu, BUTTON_STORE_HUB_HELP);
	btnStoreDonHelp = makeHelpBtn(wStoreDonations, BUTTON_STORE_DON_HELP);
	btnStoreAvaHelp = makeHelpBtn(wStoreAvatars, BUTTON_STORE_AVA_HELP);
	btnStoreBstHelp = makeHelpBtn(wStoreBoosters, BUTTON_STORE_BST_HELP);
	btnStoreVipHelp = makeHelpBtn(wStoreVip, BUTTON_STORE_VIP_HELP);
	btnStoreCardHelp = makeHelpBtn(wStoreCards, BUTTON_STORE_CARD_HELP);
	btnStorePackHelp = makeHelpBtn(wStorePacks, BUTTON_STORE_PACK_HELP);
	btnProfileHubHelp = makeHelpBtn(wPlayerProfile, BUTTON_PROFILE_HUB_HELP);
	btnEventsHubHelp = makeHelpBtn(wEventsHub, BUTTON_EVENTS_HUB_HELP);
	btnOrbsHelp = makeHelpBtn(wOrbsEvent, BUTTON_ORBS_HELP);
	btnEventsMenuHelp = makeHelpBtn(wEventsMenu, BUTTON_EVENTS_MENU_HELP);
	btnClansHelp = makeHelpBtn(wClansMenu, BUTTON_CLANS_HELP);
	btnMailboxHelp = makeHelpBtn(wMailbox, BUTTON_MAILBOX_HELP);

	pnlMailboxTable = makePanel(wMailbox);

	thMbStatus = env->addStaticText(L"ESTADO", irr::core::recti(0, 0, 10, 10), false, false, pnlMailboxTable);
	thMbItem = env->addStaticText(L"RECOMPENSA / \u00CDTEM", irr::core::recti(0, 0, 10, 10), false, false, pnlMailboxTable);
	thMbDetail = env->addStaticText(L"DETALLE", irr::core::recti(0, 0, 10, 10), false, false, pnlMailboxTable);
	thMbOrigin = env->addStaticText(L"ORIGEN", irr::core::recti(0, 0, 10, 10), false, false, pnlMailboxTable);
	thMbDate = env->addStaticText(L"FECHA", irr::core::recti(0, 0, 10, 10), false, false, pnlMailboxTable);
	thMbActions = env->addStaticText(L"ACCIONES", irr::core::recti(0, 0, 10, 10), false, false, pnlMailboxTable);
	for(auto* th : { thMbStatus, thMbItem, thMbDetail, thMbOrigin, thMbDate, thMbActions }) {
		th->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) th->setOverrideFont(loginCardDescFont);
	}

	for(int r = 0; r < 8; ++r) {
		pnlMbRow[r] = makePanel(pnlMailboxTable);
		pnlMbRow[r]->setBackgroundColor(r % 2 == 0 ? irr::video::SColor(90, 15, 23, 42) : irr::video::SColor(45, 15, 23, 42));

		stMbRowStatus[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlMbRow[r]);
		stMbRowStatus[r]->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		if(loginCardDescFont) stMbRowStatus[r]->setOverrideFont(loginCardDescFont);

		stMbRowItem[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlMbRow[r]);
		stMbRowItem[r]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginCardDescFont) stMbRowItem[r]->setOverrideFont(loginCardDescFont);

		stMbRowDetail[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlMbRow[r]);
		stMbRowDetail[r]->setWordWrap(true);
		stMbRowDetail[r]->setOverrideColor(irr::video::SColor(255, 203, 213, 225));
		if(loginCardDescFont) stMbRowDetail[r]->setOverrideFont(loginCardDescFont);

		stMbRowOrigin[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlMbRow[r]);
		stMbRowOrigin[r]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stMbRowOrigin[r]->setOverrideFont(loginCardDescFont);

		stMbRowDate[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlMbRow[r]);
		stMbRowDate[r]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) stMbRowDate[r]->setOverrideFont(loginCardDescFont);

		btnMbRowClaim[r] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlMbRow[r], BUTTON_MAILBOX_ROW_CLAIM_0 + r, L"Reclamar");
		styleDarkBtn(btnMbRowClaim[r]);
		btnMbRowClaim[r]->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		if(loginCardDescFont) btnMbRowClaim[r]->setOverrideFont(loginCardDescFont);

		btnMbRowDiscard[r] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlMbRow[r], BUTTON_MAILBOX_ROW_DISC_0 + r, L"Descartar");
		styleDarkBtn(btnMbRowDiscard[r]);
		btnMbRowDiscard[r]->setOverrideColor(irr::video::SColor(255, 252, 165, 165));
		if(loginCardDescFont) btnMbRowDiscard[r]->setOverrideFont(loginCardDescFont);

		stMbRowProcessed[r] = env->addStaticText(L"Procesado", irr::core::recti(0, 0, 10, 10), false, false, pnlMbRow[r]);
		stMbRowProcessed[r]->setOverrideColor(irr::video::SColor(255, 100, 116, 139));
		if(loginCardDescFont) stMbRowProcessed[r]->setOverrideFont(loginCardDescFont);
	}

	stMbInfo = env->addStaticText(L"Total: 0 registro(s)", irr::core::recti(0, 0, 10, 10), false, false, wMailbox);
	stMbInfo->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
	if(loginCardDescFont) stMbInfo->setOverrideFont(loginCardDescFont);

	btnMbPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wMailbox, BUTTON_MAILBOX_PREV, L"Anterior");
	styleDarkBtn(btnMbPrev);
	if(loginCardDescFont) btnMbPrev->setOverrideFont(loginCardDescFont);

	stMbPage = env->addStaticText(L"P\u00E1gina 1 de 1", irr::core::recti(0, 0, 10, 10), false, false, wMailbox);
	stMbPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stMbPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	if(loginCardDescFont) stMbPage->setOverrideFont(loginCardDescFont);

	btnMbNext = env->addButton(irr::core::recti(0, 0, 10, 10), wMailbox, BUTTON_MAILBOX_NEXT, L"Siguiente");
	styleDarkBtn(btnMbNext);
	if(loginCardDescFont) btnMbNext->setOverrideFont(loginCardDescFont);

	// 6. Ranking Menu (2-column: PvP Season + Level Ranking, 10 rows per page each)
	makeCanvas(wRankingMenu);
	stRankingTitle = env->addStaticText(L"RANKING ANI DIMENSION", irr::core::recti(0, 0, 10, 10), false, false, wRankingMenu);
	stRankingTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
	if(loginTitleFont) stRankingTitle->setOverrideFont(loginTitleFont);
	btnRankingBack = env->addButton(irr::core::recti(0, 0, 10, 10), wRankingMenu, BUTTON_RANKING_BACK, L"Volver a Lobby");
	styleDarkBtn(btnRankingBack);
	if(loginCardDescFont) btnRankingBack->setOverrideFont(loginCardDescFont);

	pnlRankPvp = makePanel(wRankingMenu);
	stRankPvpTitle = env->addStaticText(L"RANKING PVP (TEMPORADA)", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
	stRankPvpTitle->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
	if(loginCardTitleFont) stRankPvpTitle->setOverrideFont(loginCardTitleFont);
	thRankPvpPos = env->addStaticText(L"#", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
	thRankPvpUser = env->addStaticText(L"JUGADOR", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
	thRankPvpRank = env->addStaticText(L"RANGO", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
	for(auto* th : { thRankPvpPos, thRankPvpUser, thRankPvpRank }) {
		th->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) th->setOverrideFont(loginCardDescFont);
	}
	for(int r = 0; r < 10; ++r) {
		stRankPvpPos[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
		stRankPvpPos[r]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		stRankPvpUser[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
		stRankPvpUser[r]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		stRankPvpRank[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlRankPvp);
		stRankPvpRank[r]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) {
			stRankPvpPos[r]->setOverrideFont(loginCardDescFont);
			stRankPvpUser[r]->setOverrideFont(loginCardDescFont);
			stRankPvpRank[r]->setOverrideFont(loginCardDescFont);
		}
	}
	btnRankPvpPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wRankingMenu, BUTTON_RANK_PVP_PREV, L"Anterior");
	stRankPvpPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wRankingMenu);
	stRankPvpPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stRankPvpPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnRankPvpNext = env->addButton(irr::core::recti(0, 0, 10, 10), wRankingMenu, BUTTON_RANK_PVP_NEXT, L"Siguiente");
	styleDarkBtn(btnRankPvpPrev); styleDarkBtn(btnRankPvpNext);
	if(loginCardDescFont) { btnRankPvpPrev->setOverrideFont(loginCardDescFont); stRankPvpPage->setOverrideFont(loginCardDescFont); btnRankPvpNext->setOverrideFont(loginCardDescFont); }

	pnlRankLvl = makePanel(wRankingMenu);
	stRankLvlTitle = env->addStaticText(L"RANKING POR NIVEL", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
	stRankLvlTitle->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardTitleFont) stRankLvlTitle->setOverrideFont(loginCardTitleFont);
	thRankLvlPos = env->addStaticText(L"#", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
	thRankLvlUser = env->addStaticText(L"JUGADOR", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
	thRankLvlLevel = env->addStaticText(L"NIVEL", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
	for(auto* th : { thRankLvlPos, thRankLvlUser, thRankLvlLevel }) {
		th->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		if(loginCardDescFont) th->setOverrideFont(loginCardDescFont);
	}
	for(int r = 0; r < 10; ++r) {
		stRankLvlPos[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
		stRankLvlPos[r]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		stRankLvlUser[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
		stRankLvlUser[r]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		stRankLvlLevel[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlRankLvl);
		stRankLvlLevel[r]->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		if(loginCardDescFont) {
			stRankLvlPos[r]->setOverrideFont(loginCardDescFont);
			stRankLvlUser[r]->setOverrideFont(loginCardDescFont);
			stRankLvlLevel[r]->setOverrideFont(loginCardDescFont);
		}
	}
	btnRankLvlPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wRankingMenu, BUTTON_RANK_LVL_PREV, L"Anterior");
	stRankLvlPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wRankingMenu);
	stRankLvlPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stRankLvlPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	btnRankLvlNext = env->addButton(irr::core::recti(0, 0, 10, 10), wRankingMenu, BUTTON_RANK_LVL_NEXT, L"Siguiente");
	styleDarkBtn(btnRankLvlPrev); styleDarkBtn(btnRankLvlNext);
	if(loginCardDescFont) { btnRankLvlPrev->setOverrideFont(loginCardDescFont); stRankLvlPage->setOverrideFont(loginCardDescFont); btnRankLvlNext->setOverrideFont(loginCardDescFont); }

	// 7. Replays Screen (2-panel neon layout: 10-row paginated table + Lobby-style duel details)
	if(wReplay) {
		stReplayTitle = env->addStaticText(L"REPETICIONES", irr::core::recti(0, 0, 10, 10), false, false, wReplay);
		stReplayTitle->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
		if(loginTitleFont) stReplayTitle->setOverrideFont(loginTitleFont);

		pnlReplayLeft = makePanel(wReplay);
		stReplayListTitle = env->addStaticText(L"HISTORIAL DE REPETICIONES", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
		stReplayListTitle->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		if(loginCardDescFont) stReplayListTitle->setOverrideFont(loginCardDescFont);

		thReplayNum = env->addStaticText(L"#", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
		thReplayName = env->addStaticText(L"DUELO / ARCHIVO", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
		thReplayDate = env->addStaticText(L"FECHA", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
		thReplayAct = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
		thReplayAct->setVisible(false);
		for(auto* th : { thReplayNum, thReplayName, thReplayDate, thReplayAct }) {
			th->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			if(loginCardDescFont) th->setOverrideFont(loginCardDescFont);
		}
		for(int r = 0; r < 10; ++r) {
			stReplayRowNum[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
			stReplayRowNum[r]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
			stReplayRowName[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
			stReplayRowName[r]->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
			stReplayRowDate[r] = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayLeft);
			stReplayRowDate[r]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
			btnReplayRowSelect[r] = env->addButton(irr::core::recti(0, 0, 10, 10), pnlReplayLeft, BUTTON_REPLAY_ROW_0 + r, L"");
			btnReplayRowSelect[r]->setImage(tFlatBtnTrans);
			btnReplayRowSelect[r]->setPressedImage(tFlatBtnTrans);
			btnReplayRowSelect[r]->setScaleImage(true);
			btnReplayRowSelect[r]->setUseAlphaChannel(true);
			btnReplayRowSelect[r]->setDrawBorder(false);
			if(loginCardDescFont) {
				stReplayRowNum[r]->setOverrideFont(loginCardDescFont);
				stReplayRowName[r]->setOverrideFont(loginCardDescFont);
				stReplayRowDate[r]->setOverrideFont(loginCardDescFont);
				btnReplayRowSelect[r]->setOverrideFont(loginCardDescFont);
			}
		}

		btnReplayPrev = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_REPLAY_PREV, L"Anterior");
		stReplayPage = env->addStaticText(L"P\u00E1gina 1 / 1", irr::core::recti(0, 0, 10, 10), false, false, wReplay);
		stReplayPage->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stReplayPage->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
		btnReplayNext = env->addButton(irr::core::recti(0, 0, 10, 10), wReplay, BUTTON_REPLAY_NEXT, L"Siguiente");
		styleDarkBtn(btnReplayPrev); styleDarkBtn(btnReplayNext);
		if(loginCardDescFont) {
			btnReplayPrev->setOverrideFont(loginCardDescFont);
			stReplayPage->setOverrideFont(loginCardDescFont);
			btnReplayNext->setOverrideFont(loginCardDescFont);
		}

		pnlReplayRight = makePanel(wReplay);
		if(stReplayInfoTitle) {
			pnlReplayRight->addChild(stReplayInfoTitle);
			stReplayInfoTitle->setText(L"DETALLES DEL DUELO");
			stReplayInfoTitle->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
			if(loginCardDescFont) stReplayInfoTitle->setOverrideFont(loginCardDescFont);
		}
		stRepDetFile = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayRight);
		stRepDetDate = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayRight);
		stRepDetPlayer = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayRight);
		stRepDetRival = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayRight);
		stRepDetTurns = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, pnlReplayRight);
		stRepDetResult = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, pnlReplayRight);
		stRepDetFile->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		stRepDetDate->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
		stRepDetPlayer->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		stRepDetRival->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
		stRepDetTurns->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		stRepDetResult->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		if(loginCardDescFont) {
			stRepDetFile->setOverrideFont(loginCardDescFont);
			stRepDetDate->setOverrideFont(loginCardDescFont);
			stRepDetPlayer->setOverrideFont(loginCardDescFont);
			stRepDetRival->setOverrideFont(loginCardDescFont);
			stRepDetTurns->setOverrideFont(loginCardDescFont);
			stRepDetResult->setOverrideFont(loginCardDescFont);
		}
		if(btnReplayCancel) {
			styleDarkBtn(btnReplayCancel);
			if(loginCardDescFont) btnReplayCancel->setOverrideFont(loginCardDescFont);
		}
		if(btnLoadReplay) {
			pnlReplayRight->addChild(btnLoadReplay);
			styleDarkBtn(btnLoadReplay);
			btnLoadReplay->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
			if(loginCardDescFont) btnLoadReplay->setOverrideFont(loginCardDescFont);
		}
		if(btnRenameReplay) {
			pnlReplayRight->addChild(btnRenameReplay);
			styleDarkBtn(btnRenameReplay);
			btnRenameReplay->setOverrideColor(irr::video::SColor(255, 192, 132, 252));
			if(loginCardDescFont) btnRenameReplay->setOverrideFont(loginCardDescFont);
		}
		if(btnDeleteReplay) {
			pnlReplayRight->addChild(btnDeleteReplay);
			styleDarkBtn(btnDeleteReplay);
			btnDeleteReplay->setOverrideColor(irr::video::SColor(255, 248, 113, 113));
			if(loginCardDescFont) btnDeleteReplay->setOverrideFont(loginCardDescFont);
		}
	}

	// Non-window dark-glass neon confirmation overlay (100% opaque so text is always crisp)
	wConfirmPurchase = env->addStaticText(L"", irr::core::recti(0, 0, 500, 210), false, false, 0, -1, true);
	wConfirmPurchase->setBackgroundColor(irr::video::SColor(255, 10, 16, 32));
	wConfirmPurchase->setVisible(false);
	stConfirmPurchaseTitle = env->addStaticText(L"CONFIRMAR ACCI\u00D3N", irr::core::recti(20, 14, 480, 44), false, false, wConfirmPurchase);
	stConfirmPurchaseTitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stConfirmPurchaseTitle->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	if(loginCardTitleFont) stConfirmPurchaseTitle->setOverrideFont(loginCardTitleFont);
	else if(loginUiFont) stConfirmPurchaseTitle->setOverrideFont(loginUiFont);
	stConfirmPurchaseMsg = env->addStaticText(L"", irr::core::recti(20, 52, 480, 144), false, true, wConfirmPurchase);
	stConfirmPurchaseMsg->setWordWrap(true);
	stConfirmPurchaseMsg->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	stConfirmPurchaseMsg->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	if(loginCardDescFont) stConfirmPurchaseMsg->setOverrideFont(loginCardDescFont);
	btnConfirmYes = env->addButton(irr::core::recti(20, 154, 240, 194), wConfirmPurchase, BUTTON_CONFIRM_YES, L"S\u00ED, Confirmar");
	btnConfirmNo = env->addButton(irr::core::recti(260, 154, 480, 194), wConfirmPurchase, BUTTON_CONFIRM_NO, L"Cancelar");
	styleCyanBtn(btnConfirmYes);
	styleDarkBtn(btnConfirmNo);
	if(loginCardDescFont) {
		btnConfirmYes->setOverrideFont(loginCardDescFont);
		btnConfirmNo->setOverrideFont(loginCardDescFont);
	}

	// Unified Post-Duel Reward Window (uses bg_reward.jpg)
	wDuelReward = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, false, 0, -1, false);
	wDuelReward->setBackgroundColor(irr::video::SColor(255, 11, 15, 25));
	wDuelReward->setVisible(false);

	imgDuelRewardBg = env->addImage(irr::core::recti(0, 0, 10, 10), wDuelReward);
	imgDuelRewardBg->setScaleImage(true);
	imgDuelRewardBg->setUseAlphaChannel(false);

	stDuelRewardHeader = env->addStaticText(L"\u00A1\u00A1 VICTORIA EN DUELO !!", irr::core::recti(0, 0, 10, 10), false, false, wDuelReward, -1, false);
	stDuelRewardHeader->setBackgroundColor(irr::video::SColor(230, 15, 23, 42));
	stDuelRewardHeader->setOverrideColor(irr::video::SColor(255, 255, 215, 80));
	stDuelRewardHeader->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);

	stDuelRewardTable = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wDuelReward, -1, false);
	stDuelRewardTable->setBackgroundColor(irr::video::SColor(215, 12, 18, 30));
	stDuelRewardTable->setOverrideColor(irr::video::SColor(255, 255, 215, 80));

	stDuelRewardColConcept = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, stDuelRewardTable, -1, false);
	stDuelRewardColConcept->setOverrideColor(irr::video::SColor(255, 230, 240, 255));
	stDuelRewardColExp = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, stDuelRewardTable, -1, false);
	stDuelRewardColExp->setOverrideColor(irr::video::SColor(255, 147, 197, 253));
	stDuelRewardColExp->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_UPPERLEFT);
	stDuelRewardColSS = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, stDuelRewardTable, -1, false);
	stDuelRewardColSS->setOverrideColor(irr::video::SColor(255, 110, 231, 183));
	stDuelRewardColSS->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_UPPERLEFT);

	stDuelRewardTotal = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wDuelReward, -1, false);
	stDuelRewardTotal->setBackgroundColor(irr::video::SColor(235, 12, 36, 52));
	stDuelRewardTotal->setOverrideColor(irr::video::SColor(255, 110, 245, 200));
	stDuelRewardTotal->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);

	stDuelRewardEventBox = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wDuelReward, -1, false);
	stDuelRewardEventBox->setBackgroundColor(irr::video::SColor(215, 12, 18, 30));
	stDuelRewardEventBox->setOverrideColor(irr::video::SColor(255, 255, 215, 80));

	imgDuelRewardEvent = env->addImage(irr::core::recti(0, 0, 10, 10), wDuelReward);
	imgDuelRewardEvent->setScaleImage(true);
	imgDuelRewardEvent->setUseAlphaChannel(true);
	imgDuelRewardEvent->setVisible(false);

	stDuelRewardEventText = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wDuelReward, -1, false);
	stDuelRewardEventText->setOverrideColor(irr::video::SColor(255, 252, 225, 130));
	stDuelRewardEventText->setWordWrap(true);

	stDuelRewardLuck = env->addStaticText(L"SUERTE TOTAL: +0.0%", irr::core::recti(0, 0, 10, 10), false, false, wDuelReward, -1, false);
	stDuelRewardLuck->setBackgroundColor(irr::video::SColor(220, 14, 24, 42));
	stDuelRewardLuck->setOverrideColor(irr::video::SColor(255, 125, 211, 252));
	stDuelRewardLuck->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);

	imgDuelRewardCard = env->addImage(irr::core::recti(0, 0, 10, 10), wDuelReward);
	imgDuelRewardCard->setScaleImage(true);
	imgDuelRewardCard->setUseAlphaChannel(true);

	stDuelRewardCardInfo = env->addStaticText(L"", irr::core::recti(0, 0, 10, 10), false, true, wDuelReward, -1, false);
	stDuelRewardCardInfo->setBackgroundColor(irr::video::SColor(220, 12, 16, 26));
	stDuelRewardCardInfo->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
	stDuelRewardCardInfo->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
	btnDuelRewardCardPrev = env->addButton(irr::core::recti(0, 0, 28, 42), wDuelReward, BUTTON_DUEL_REWARD_CARD_PREV, L"<");
	btnDuelRewardCardNext = env->addButton(irr::core::recti(0, 0, 28, 42), wDuelReward, BUTTON_DUEL_REWARD_CARD_NEXT, L">");
	for(auto* cb : { btnDuelRewardCardPrev, btnDuelRewardCardNext }) {
		cb->setVisible(false);
		cb->setDrawBorder(true);
	}
	stDuelRewardCardInfo->setWordWrap(true);

	btnDuelRewardSaveReplay = env->addButton(irr::core::recti(0, 0, 10, 10), wDuelReward, BUTTON_DUEL_REWARD_SAVE_REPLAY, L"GUARDAR REPETICION");
	btnDuelRewardRematch = env->addButton(irr::core::recti(0, 0, 10, 10), wDuelReward, BUTTON_DUEL_REWARD_REMATCH, L"REVANCHA");
	btnDuelRewardAccept = env->addButton(irr::core::recti(0, 0, 10, 10), wDuelReward, BUTTON_DUEL_REWARD_ACCEPT, L"ACEPTAR");
	styleDarkBtn(btnDuelRewardSaveReplay);
	styleDarkBtn(btnDuelRewardRematch);
	styleCyanBtn(btnDuelRewardAccept);

	ResizeEconomyScreens();
}

void Game::ShowScreenHelpModal(const wchar_t* title, const wchar_t* body) {
	if(!wMyAvaHelpModal) return;
	if(title) wMyAvaHelpModal->setText(title);
	if(stMyAvaHelpText && body) stMyAvaHelpText->setText(body);
	wMyAvaHelpModal->setVisible(true);
	env->getRootGUIElement()->bringToFront(wMyAvaHelpModal);
}

void Game::ResizeEconomyScreens() {
	const irr::s32 W = window_size.Width;
	const irr::s32 H = window_size.Height;
	if(W <= 0 || H <= 0) return;
	const irr::s32 navH = Scale(48);
	const irr::s32 pad = std::max<irr::s32>(Scale(16), W / 45);
	const irr::s32 topY = navH + Scale(14);
	const irr::s32 botY = H - pad;
	const irr::s32 splitX = (W * 46) / 100;
	const irr::s32 leftL = pad, leftR = splitX - pad / 2;
	const irr::s32 rightL = splitX + pad / 2, rightR = W - pad;
	const irr::s32 rx = rightL + Scale(16);
	const irr::s32 rw = std::max<irr::s32>(120, rightR - rx - Scale(16));
	const irr::s32 lx = leftL + Scale(16);
	const irr::s32 lw = std::max<irr::s32>(120, leftR - lx - Scale(16));
	const irr::s32 btnH = Scale(38);

	auto fitImage = [&](irr::gui::IGUIImage* img, irr::s32 cx, irr::s32 iy, irr::s32 maxW, irr::s32 maxH) {
		if(!img) return;
		irr::s32 iw = (irr::s32)(maxH * 0.747f);
		irr::s32 ih = maxH;
		if(img->getImage()) {
			auto osz = img->getImage()->getOriginalSize();
			if(osz.Width > 0 && osz.Height > 0)
				iw = (irr::s32)((double)ih * osz.Width / osz.Height);
		}
		if(iw > maxW) {
			if(iw > 0) ih = (irr::s32)((double)ih * maxW / iw);
			iw = maxW;
		}
		img->setRelativePosition(irr::core::recti(cx - iw / 2, iy, cx + iw / 2, iy + ih));
	};

	auto placeHeaderHelp = [&](irr::gui::IGUIStaticText* title, irr::s32 fallbackW, irr::gui::IGUIButton* helpBtn, irr::gui::IGUIStaticText* descToHide) {
		irr::s32 titleW = fallbackW;
		if(title) {
			irr::gui::IGUIFont* f = title->getOverrideFont() ? title->getOverrideFont() : (env->getSkin() ? env->getSkin()->getFont() : nullptr);
			if(f && title->getText()) {
				titleW = (irr::s32)f->getDimension(title->getText()).Width + Scale(12);
			}
			irr::s32 maxW = std::max<irr::s32>(Scale(160), W - 2 * pad - Scale(220));
			if(titleW > maxW) titleW = maxW;
			title->setRelativePosition(irr::core::recti(pad, topY, pad + titleW, topY + Scale(32)));
		}
		if(helpBtn) helpBtn->setRelativePosition(irr::core::recti(pad + titleW + Scale(12), topY + Scale(2), pad + titleW + Scale(46), topY + Scale(32)));
		if(descToHide) descToHide->setVisible(false);
	};

	// 1. Store Menu (5 cards per row paginated, matching Img 3 reference)
	if(wStoreMenu) {
		wStoreMenu->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStoreTitle, Scale(285), btnStoreHubHelp, stStoreDesc);
		if(stStoreBalance) stStoreBalance->setVisible(false);
		if(stStoreBalanceCD) stStoreBalanceCD->setVisible(false);
		btnStoreBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(12);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 availH = std::max<irr::s32>(Scale(250), gridBot - gridTop);
		const irr::s32 cardH = std::min<irr::s32>(Scale(520), availH);
		const irr::s32 cy = gridTop + (availH - cardH) / 2;
		for(int si = 0; si < 6; ++si) {
			bool isVisibleOnPage = (storeHubPage == 0 && si < 5) || (storeHubPage == 1 && si == 5);
			if(wStoreHubCards[si]) {
				wStoreHubCards[si]->setVisible(isVisibleOnPage);
				if(btnStoreHubActions[si]) btnStoreHubActions[si]->setVisible(isVisibleOnPage);
				if(isVisibleOnPage) {
					int col = (storeHubPage == 0) ? si : 0;
					irr::s32 cx = pad + col * (cardW + gap);
					wStoreHubCards[si]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
					irr::s32 btnH = Scale(34);
					irr::s32 by = cardH - btnH - Scale(12);
					if(btnStoreHubActions[si])
						btnStoreHubActions[si]->setRelativePosition(irr::core::recti(Scale(10), by, cardW - Scale(10), by + btnH));
					irr::s32 dy = by - Scale(102);
					if(stStoreHubDescs[si])
						stStoreHubDescs[si]->setRelativePosition(irr::core::recti(Scale(10), dy, cardW - Scale(10), by - Scale(6)));
					irr::s32 ty = dy - Scale(28);
					if(stStoreHubTitles[si])
						stStoreHubTitles[si]->setRelativePosition(irr::core::recti(Scale(10), ty, cardW - Scale(10), dy - Scale(6)));
					irr::s32 icH = ty - Scale(18);
					fitImage(imgStoreHubIcons[si], cardW / 2, Scale(8), cardW - Scale(16), icH);
				}
			}
		}
		irr::s32 py = botY - pageBarH;
		if(btnStoreHubPrev) btnStoreHubPrev->setRelativePosition(irr::core::recti(W / 2 - Scale(170), py, W / 2 - Scale(60), botY));
		if(stStoreHubPage) stStoreHubPage->setRelativePosition(irr::core::recti(W / 2 - Scale(55), py, W / 2 + Scale(55), botY));
		if(btnStoreHubNext) btnStoreHubNext->setRelativePosition(irr::core::recti(W / 2 + Scale(60), py, W / 2 + Scale(170), botY));
	}

	// 1b. Store Donations & Cristales (CD) (5-column card grid)
	if(wStoreDonations) {
		wStoreDonations->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStoreDonTitle, Scale(520), btnStoreDonHelp, stStoreDonDesc);
		btnStoreDonBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 gap = Scale(12);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 availH = std::max<irr::s32>(Scale(250), botY - gridTop);
		const irr::s32 cardH = std::min<irr::s32>(Scale(520), availH);
		const irr::s32 cy = gridTop + (availH - cardH) / 2;
		for(int di = 0; di < 5; ++di) {
			irr::s32 cx = pad + di * (cardW + gap);
			if(wDonCards[di]) {
				wDonCards[di]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 btnH = Scale(34);
				irr::s32 by = cardH - btnH - Scale(14);
				if(btnDonSolicitar[di]) btnDonSolicitar[di]->setRelativePosition(irr::core::recti(Scale(12), by, cardW - Scale(12), by + btnH));
				irr::s32 py = by - Scale(36);
				if(stDonPrices[di]) stDonPrices[di]->setRelativePosition(irr::core::recti(Scale(12), py, cardW - Scale(12), by - Scale(14)));
				irr::s32 dy = py - Scale(92);
				if(stDonDescs[di]) stDonDescs[di]->setRelativePosition(irr::core::recti(Scale(12), dy, cardW - Scale(12), py - Scale(8)));
				irr::s32 ay = dy - Scale(24);
				if(stDonAmounts[di]) stDonAmounts[di]->setRelativePosition(irr::core::recti(Scale(12), ay, cardW - Scale(12), dy - Scale(4)));
				irr::s32 ty = ay - Scale(26);
				if(stDonTitles[di]) stDonTitles[di]->setRelativePosition(irr::core::recti(Scale(12), ty, cardW - Scale(12), ay - Scale(4)));
				irr::s32 icH = std::max<irr::s32>(Scale(72), ty - Scale(24));
				fitImage(imgDonIcons[di], cardW / 2, Scale(12), cardW - Scale(32), icH);
			}
		}
	}

	// 2. Store Avatars (5x2 card grid + search + pagination)
	if(wStoreAvatars) {
		wStoreAvatars->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStoreAvaTitle, Scale(150), btnStoreAvaHelp, stStoreAvaBanner);
		if(stStoreAvaBalance) stStoreAvaBalance->setVisible(false);
		if(stStoreAvaBalanceCD) stStoreAvaBalanceCD->setVisible(false);
		btnStoreAvaBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		ebStoreAvaSearch->setRelativePosition(irr::core::recti(pad, topY + Scale(64), pad + Scale(280), topY + Scale(92)));
		btnStoreAvaSearch->setRelativePosition(irr::core::recti(pad + Scale(288), topY + Scale(64), pad + Scale(378), topY + Scale(92)));

		const irr::s32 gridTop = topY + Scale(102);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(10);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 cardH = std::max<irr::s32>(Scale(140), (gridBot - gridTop - gap) / 2);
		for(int i = 0; i < 10; ++i) {
			int row = i / 5;
			int col = i % 5;
			irr::s32 cx = pad + col * (cardW + gap);
			irr::s32 cy = gridTop + row * (cardH + gap);
			if(wAvaCards[i]) {
				wAvaCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 icH = cardH - Scale(84);
				fitImage(imgAvaCardIcons[i], cardW / 2, Scale(6), cardW - Scale(16), icH);
				if(btnAvaCardPreview[i] && imgAvaCardIcons[i])
					btnAvaCardPreview[i]->setRelativePosition(imgAvaCardIcons[i]->getRelativePosition());
				if(stAvaCardTitles[i]) stAvaCardTitles[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(76), cardW - Scale(8), cardH - Scale(54)));
				if(stAvaCardStats[i]) stAvaCardStats[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(54), cardW - Scale(8), cardH - Scale(36)));
				bool hasSS = btnAvaCardBuySS[i] && btnAvaCardBuySS[i]->isVisible();
				bool hasCD = btnAvaCardBuyCD[i] && btnAvaCardBuyCD[i]->isVisible();
				if(hasSS && hasCD) {
					irr::s32 halfB = (cardW - Scale(22)) / 2;
					btnAvaCardBuySS[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(34), Scale(8) + halfB, cardH - Scale(8)));
					btnAvaCardBuyCD[i]->setRelativePosition(irr::core::recti(Scale(14) + halfB, cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
				} else if(hasSS) {
					btnAvaCardBuySS[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
				} else if(hasCD) {
					btnAvaCardBuyCD[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
				}
			}
		}
		irr::s32 py = botY - pageBarH;
		btnStoreAvaPrev->setRelativePosition(irr::core::recti(W / 2 - Scale(170), py, W / 2 - Scale(60), botY));
		stStoreAvaPage->setRelativePosition(irr::core::recti(W / 2 - Scale(55), py, W / 2 + Scale(55), botY));
		btnStoreAvaNext->setRelativePosition(irr::core::recti(W / 2 + Scale(60), py, W / 2 + Scale(170), botY));
		if(wAvatarPreviewOverlay) {
			irr::s32 pw = std::min<irr::s32>(Scale(440), W - 2 * pad);
			irr::s32 ph = std::min<irr::s32>(Scale(480), H - navH - Scale(30));
			wAvatarPreviewOverlay->setRelativePosition(irr::core::recti((W - pw) / 2, navH + (H - navH - ph) / 2, (W + pw) / 2, navH + (H - navH + ph) / 2));
			irr::s32 avH = ph - Scale(125);
			fitImage(imgAvatarPreview, pw / 2, Scale(14), pw - Scale(40), avH);
			if(stAvatarPreviewName) stAvatarPreviewName->setRelativePosition(irr::core::recti(Scale(16), Scale(20) + avH, pw - Scale(16), Scale(48) + avH));
			if(stAvatarPreviewStats) stAvatarPreviewStats->setRelativePosition(irr::core::recti(Scale(16), Scale(48) + avH, pw - Scale(16), ph - Scale(52)));
			if(btnAvatarPreviewClose) btnAvatarPreviewClose->setRelativePosition(irr::core::recti((pw - Scale(160)) / 2, ph - Scale(46), (pw + Scale(160)) / 2, ph - Scale(10)));
		}
	}

	// 3. Store Boosters (5x2 card grid + filter tabs + pagination)
	if(wStoreBoosters) {
		wStoreBoosters->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStoreBstTitle, Scale(340), btnStoreBstHelp, stStoreBstBanner);
		if(stStoreBstBalance) stStoreBstBalance->setVisible(false);
		if(stStoreBstBalanceCD) stStoreBstBalanceCD->setVisible(false);
		btnStoreBstBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		for(int fi = 0; fi < 4; ++fi) {
			irr::s32 fx = pad + fi * Scale(104);
			if(btnStoreBstFilt[fi]) btnStoreBstFilt[fi]->setRelativePosition(irr::core::recti(fx, topY + Scale(64), fx + Scale(96), topY + Scale(92)));
		}
		const irr::s32 gridTop = topY + Scale(102);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(10);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 cardH = std::max<irr::s32>(Scale(140), (gridBot - gridTop - gap) / 2);
		for(int i = 0; i < 10; ++i) {
			int row = i / 5;
			int col = i % 5;
			irr::s32 cx = pad + col * (cardW + gap);
			irr::s32 cy = gridTop + row * (cardH + gap);
			if(wBstCards[i]) {
				wBstCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 icH = cardH - Scale(66);
				fitImage(imgBstCardIcons[i], cardW / 2, Scale(8), cardW - Scale(16), icH);
				if(stBstCardTitles[i]) stBstCardTitles[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(56), cardW - Scale(8), cardH - Scale(36)));
				if(stBstCardStats[i]) stBstCardStats[i]->setVisible(false);
				irr::s32 halfB = (cardW - Scale(22)) / 2;
				if(btnBstCardBuySS[i]) btnBstCardBuySS[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(34), Scale(8) + halfB, cardH - Scale(8)));
				if(btnBstCardBuyCD[i]) btnBstCardBuyCD[i]->setRelativePosition(irr::core::recti(Scale(14) + halfB, cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
			}
		}
		irr::s32 py = botY - pageBarH;
		btnStoreBstPrev->setRelativePosition(irr::core::recti(W / 2 - Scale(170), py, W / 2 - Scale(60), botY));
		stStoreBstPage->setRelativePosition(irr::core::recti(W / 2 - Scale(55), py, W / 2 + Scale(55), botY));
		btnStoreBstNext->setRelativePosition(irr::core::recti(W / 2 + Scale(60), py, W / 2 + Scale(170), botY));
	}

	// 3b. Store VIP (4-column card grid, matching Img 3 style)
	if(wStoreVip) {
		wStoreVip->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStoreVipTitle, Scale(290), btnStoreVipHelp, nullptr);
		if(stStoreVipBalance) stStoreVipBalance->setVisible(false);
		if(stStoreVipBalanceCD) stStoreVipBalanceCD->setVisible(false);
		btnStoreVipBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		stStoreVipActive->setRelativePosition(irr::core::recti(pad + Scale(345), topY + Scale(4), W - pad - Scale(178), topY + Scale(34)));

		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 gap = Scale(12);
		const int vipCnt = std::max(1, std::min(6, (int)storeVips.size()));
		const irr::s32 cardW = (W - 2 * pad - (vipCnt - 1) * gap) / vipCnt;
		const irr::s32 availH = std::max<irr::s32>(Scale(250), botY - gridTop);
		const irr::s32 cardH = std::min<irr::s32>(Scale(520), availH);
		const irr::s32 cy = gridTop + (availH - cardH) / 2;
		for(int i = 0; i < 6; ++i) {
			irr::s32 cx = pad + i * (cardW + gap);
			if(wVipCards[i]) {
				wVipCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 btnH = Scale(34);
				irr::s32 by = cardH - btnH - Scale(14);
				if(btnVipCardBuy[i]) btnVipCardBuy[i]->setRelativePosition(irr::core::recti(Scale(12), by, cardW - Scale(12), by + btnH));
				if(stVipCardPrices[i]) stVipCardPrices[i]->setVisible(false);
				irr::s32 dy = by - Scale(138);
				if(stVipCardDescs[i]) stVipCardDescs[i]->setRelativePosition(irr::core::recti(Scale(12), dy, cardW - Scale(12), by - Scale(18)));
				irr::s32 ty = dy - Scale(28);
				if(stVipCardTitles[i]) stVipCardTitles[i]->setRelativePosition(irr::core::recti(Scale(12), ty, cardW - Scale(12), dy - Scale(4)));
				irr::s32 icH = std::max<irr::s32>(Scale(72), ty - Scale(24));
				fitImage(imgVipCardIcons[i], cardW / 2, Scale(12), cardW - Scale(32), icH);
			}
		}
	}

	// 3c. Store Cards (7x2 card grid + search + currency filter + pagination)
	if(wStoreCards) {
		wStoreCards->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStoreCardsTitle, Scale(240), btnStoreCardHelp, stStoreCardsBanner);
		if(stStoreCardsBalance) stStoreCardsBalance->setVisible(false);
		if(stStoreCardsBalanceCD) stStoreCardsBalanceCD->setVisible(false);
		btnStoreCardBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		ebStoreCardSearch->setRelativePosition(irr::core::recti(pad, topY + Scale(64), pad + Scale(260), topY + Scale(92)));
		btnStoreCardSearch->setRelativePosition(irr::core::recti(pad + Scale(268), topY + Scale(64), pad + Scale(350), topY + Scale(92)));
		for(int fi = 0; fi < 3; ++fi) {
			irr::s32 fx = W - pad - (3 - fi) * Scale(124);
			if(btnStoreCardFilt[fi]) btnStoreCardFilt[fi]->setRelativePosition(irr::core::recti(fx, topY + Scale(64), fx + Scale(116), topY + Scale(92)));
		}

		const irr::s32 gridTop = topY + Scale(102);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(8);
		const irr::s32 cardW = (W - 2 * pad - 6 * gap) / 7;
		const irr::s32 cardH = std::max<irr::s32>(Scale(140), (gridBot - gridTop - gap) / 2);
		for(int i = 0; i < 14; ++i) {
			int row = i / 7;
			int col = i % 7;
			irr::s32 cx = pad + col * (cardW + gap);
			irr::s32 cy = gridTop + row * (cardH + gap);
			if(wCardCards[i]) {
				wCardCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 maxArtH = cardH - Scale(78);
				irr::s32 maxArtW = cardW - Scale(10);
				irr::s32 artH = maxArtH;
				irr::s32 artW = (artH * 177) / 254;
				if(artW > maxArtW) { artW = maxArtW; artH = (artW * 254) / 177; }
				if(imgCardCardArts[i]) imgCardCardArts[i]->setRelativePosition(irr::core::recti((cardW - artW) / 2, Scale(4), (cardW + artW) / 2, Scale(4) + artH));
				if(stCardCardTitles[i]) stCardCardTitles[i]->setRelativePosition(irr::core::recti(Scale(4), cardH - Scale(72), cardW - Scale(4), cardH - Scale(52)));
				if(stCardCardMeta[i]) stCardCardMeta[i]->setRelativePosition(irr::core::recti(Scale(4), cardH - Scale(52), cardW - Scale(4), cardH - Scale(36)));
				bool hasSS = btnCardCardBuySS[i] && btnCardCardBuySS[i]->isVisible();
				bool hasCD = btnCardCardBuyCD[i] && btnCardCardBuyCD[i]->isVisible();
				if(hasSS && hasCD) {
					irr::s32 halfB = (cardW - Scale(18)) / 2;
					btnCardCardBuySS[i]->setRelativePosition(irr::core::recti(Scale(6), cardH - Scale(34), Scale(6) + halfB, cardH - Scale(8)));
					btnCardCardBuyCD[i]->setRelativePosition(irr::core::recti(Scale(12) + halfB, cardH - Scale(34), cardW - Scale(6), cardH - Scale(8)));
				} else if(hasSS) {
					btnCardCardBuySS[i]->setRelativePosition(irr::core::recti(Scale(6), cardH - Scale(34), cardW - Scale(6), cardH - Scale(8)));
				} else if(hasCD) {
					btnCardCardBuyCD[i]->setRelativePosition(irr::core::recti(Scale(6), cardH - Scale(34), cardW - Scale(6), cardH - Scale(8)));
				}
			}
		}
		irr::s32 py = botY - pageBarH;
		btnStoreCardPrev->setRelativePosition(irr::core::recti(W / 2 - Scale(170), py, W / 2 - Scale(60), botY));
		stStoreCardPage->setRelativePosition(irr::core::recti(W / 2 - Scale(55), py, W / 2 + Scale(55), botY));
		btnStoreCardNext->setRelativePosition(irr::core::recti(W / 2 + Scale(60), py, W / 2 + Scale(170), botY));
	}

	// 3d. Store Packs (6x2 card grid + search + pagination + visual pool overlay)
	if(wStorePacks) {
		wStorePacks->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stStorePacksTitle, Scale(280), btnStorePackHelp, stStorePacksBanner);
		if(stStorePacksBalance) stStorePacksBalance->setVisible(false);
		if(stStorePacksBalanceCD) stStorePacksBalanceCD->setVisible(false);
		btnStorePackBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		ebStorePackSearch->setRelativePosition(irr::core::recti(pad, topY + Scale(64), pad + Scale(280), topY + Scale(92)));
		btnStorePackSearch->setRelativePosition(irr::core::recti(pad + Scale(288), topY + Scale(64), pad + Scale(378), topY + Scale(92)));

		const irr::s32 gridTop = topY + Scale(102);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(14);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 cardH = std::max<irr::s32>(Scale(320), gridBot - gridTop);
		for(int i = 0; i < 12; ++i) {
			if(i >= 5) {
				if(wPackCards[i]) wPackCards[i]->setVisible(false);
				continue;
			}
			irr::s32 cx = pad + i * (cardW + gap);
			irr::s32 cy = gridTop;
			if(wPackCards[i]) {
				wPackCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 btnH = Scale(28);
				irr::s32 btnGap = Scale(6);
				irr::s32 yView = cardH - Scale(10) - btnH;
				irr::s32 yBuyCD = yView - btnGap - btnH;
				irr::s32 yBuySS = yBuyCD - btnGap - btnH;
				irr::s32 yProg = yBuySS - Scale(22);
				irr::s32 yDesc = yProg - Scale(22);
				irr::s32 yTitle = yDesc - Scale(42);
				if(btnPackCardView[i]) btnPackCardView[i]->setRelativePosition(irr::core::recti(Scale(10), yView, cardW - Scale(10), yView + btnH));
				if(btnPackCardBuyCD[i]) btnPackCardBuyCD[i]->setRelativePosition(irr::core::recti(Scale(10), yBuyCD, cardW - Scale(10), yBuyCD + btnH));
				if(btnPackCardBuy[i]) btnPackCardBuy[i]->setRelativePosition(irr::core::recti(Scale(10), yBuySS, cardW - Scale(10), yBuySS + btnH));
				if(stPackCardProgress[i]) stPackCardProgress[i]->setRelativePosition(irr::core::recti(Scale(10), yProg, cardW - Scale(10), yBuySS - Scale(2)));
				if(stPackCardDescs[i]) stPackCardDescs[i]->setRelativePosition(irr::core::recti(Scale(10), yDesc, cardW - Scale(10), yProg - Scale(2)));
				if(stPackCardTitles[i]) stPackCardTitles[i]->setRelativePosition(irr::core::recti(Scale(10), yTitle, cardW - Scale(10), yDesc - Scale(2)));
				irr::s32 maxArtH = yTitle - Scale(14);
				irr::s32 artH = std::max<irr::s32>(Scale(90), maxArtH);
				irr::s32 artW = (artH * 177) / 254;
				if(artW > cardW - Scale(20)) { artW = cardW - Scale(20); artH = (artW * 254) / 177; }
				if(imgPackCardArts[i]) imgPackCardArts[i]->setRelativePosition(irr::core::recti((cardW - artW) / 2, Scale(10), (cardW + artW) / 2, Scale(10) + artH));
			}
		}
		irr::s32 py = botY - pageBarH;
		btnStorePackPrev->setRelativePosition(irr::core::recti(W / 2 - Scale(170), py, W / 2 - Scale(60), botY));
		stStorePackPage->setRelativePosition(irr::core::recti(W / 2 - Scale(55), py, W / 2 + Scale(55), botY));
		btnStorePackNext->setRelativePosition(irr::core::recti(W / 2 + Scale(60), py, W / 2 + Scale(170), botY));

		if(wPackPoolOverlay) {
			irr::s32 ow = W - 2 * pad;
			irr::s32 oh = botY - topY;
			wPackPoolOverlay->setRelativePosition(irr::core::recti(pad, topY, pad + ow, topY + oh));
			if(stPackPoolTitle) stPackPoolTitle->setRelativePosition(irr::core::recti(Scale(16), Scale(12), ow - Scale(140), Scale(42)));
			if(btnPackPoolClose) btnPackPoolClose->setRelativePosition(irr::core::recti(ow - Scale(128), Scale(10), ow - Scale(16), Scale(42)));
			const irr::s32 pTop = Scale(52);
			const irr::s32 pBot = oh - Scale(48);
			const irr::s32 pGap = Scale(10);
			const irr::s32 pColW = (ow - Scale(32) - 5 * pGap) / 6;
			const irr::s32 pRowH = std::max<irr::s32>(Scale(120), (pBot - pTop - pGap) / 2);
			for(int i = 0; i < 12; ++i) {
				int r = i / 6;
				int c = i % 6;
				irr::s32 px = Scale(16) + c * (pColW + pGap);
				irr::s32 ppy = pTop + r * (pRowH + pGap);
				if(wPackPoolCards[i]) {
					wPackPoolCards[i]->setRelativePosition(irr::core::recti(px, ppy, px + pColW, ppy + pRowH));
					irr::s32 aH = std::max<irr::s32>(Scale(56), pRowH - Scale(56));
					irr::s32 aW = (aH * 177) / 254;
					if(aW > pColW - Scale(12)) { aW = pColW - Scale(12); aH = (aW * 254) / 177; }
					if(imgPackPoolArts[i]) imgPackPoolArts[i]->setRelativePosition(irr::core::recti((pColW - aW) / 2, Scale(6), (pColW + aW) / 2, Scale(6) + aH));
					if(stPackPoolNames[i]) stPackPoolNames[i]->setRelativePosition(irr::core::recti(Scale(6), Scale(8) + aH, pColW - Scale(6), pRowH - Scale(4)));
				}
			}
			irr::s32 barY = oh - Scale(40);
			if(btnPackPoolPrev) btnPackPoolPrev->setRelativePosition(irr::core::recti(ow / 2 - Scale(170), barY, ow / 2 - Scale(60), oh - Scale(8)));
			if(stPackPoolPage) stPackPoolPage->setRelativePosition(irr::core::recti(ow / 2 - Scale(55), barY, ow / 2 + Scale(55), oh - Scale(8)));
			if(btnPackPoolNext) btnPackPoolNext->setRelativePosition(irr::core::recti(ow / 2 + Scale(60), barY, ow / 2 + Scale(170), oh - Scale(8)));
		}
	}
	if(wPackRevealOverlay) {
		irr::s32 rw = std::min<irr::s32>(Scale(680), W - 2 * pad);
		irr::s32 rh = std::min<irr::s32>(Scale(430), H - navH - Scale(30));
		wPackRevealOverlay->setRelativePosition(irr::core::recti((W - rw) / 2, navH + (H - navH - rh) / 2, (W + rw) / 2, navH + (H - navH + rh) / 2));
		if(stPackRevealTitle) stPackRevealTitle->setRelativePosition(irr::core::recti(Scale(16), Scale(12), rw - Scale(16), Scale(44)));
		irr::s32 cGap = Scale(18);
		irr::s32 colW = (rw - Scale(48) - 2 * cGap) / 3;
		irr::s32 aH = std::max<irr::s32>(Scale(140), rh - Scale(165));
		irr::s32 aW = (aH * 177) / 254;
		if(aW > colW) { aW = colW; aH = (aW * 254) / 177; }
		for(int i = 0; i < 3; ++i) {
			irr::s32 cx = Scale(24) + i * (colW + cGap);
			if(imgPackRevealArts[i]) imgPackRevealArts[i]->setRelativePosition(irr::core::recti(cx + (colW - aW) / 2, Scale(52), cx + (colW + aW) / 2, Scale(52) + aH));
			if(stPackRevealNames[i]) stPackRevealNames[i]->setRelativePosition(irr::core::recti(cx, Scale(58) + aH, cx + colW, rh - Scale(54)));
		}
		if(btnPackRevealAccept) btnPackRevealAccept->setRelativePosition(irr::core::recti((rw - Scale(180)) / 2, rh - Scale(46), (rw + Scale(180)) / 2, rh - Scale(10)));
	}

	// 4. Player Profile Hub (4x2 neon cards)
	if(wPlayerProfile) {
		wPlayerProfile->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stProfileTitle, Scale(265), btnProfileHubHelp, stProfileSubtitle);
		btnProfileBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 gap = Scale(14);
		const irr::s32 cardW = (W - 2 * pad - 3 * gap) / 4;
		const irr::s32 cardH = std::max<irr::s32>(Scale(130), (botY - gridTop - gap) / 2);
		if(wProfileHubCards[7]) wProfileHubCards[7]->setVisible(false);
		for(int hi = 0; hi < 7; ++hi) {
			irr::s32 cx, cy;
			if(hi < 4) {
				cx = pad + hi * (cardW + gap);
				cy = gridTop;
			} else {
				irr::s32 row2Pad = (W - (3 * cardW + 2 * gap)) / 2;
				cx = row2Pad + (hi - 4) * (cardW + gap);
				cy = gridTop + cardH + gap;
			}
			if(wProfileHubCards[hi]) {
				wProfileHubCards[hi]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 maxIcW = cardW - Scale(24);
				irr::s32 maxIcH = std::max<irr::s32>(Scale(56), (cardH * 38) / 100);
				irr::s32 icH = maxIcH;
				irr::s32 icW = (icH * 669) / 373;
				if(imgProfileHubIcons[hi] && imgProfileHubIcons[hi]->getImage()) {
					auto osz = imgProfileHubIcons[hi]->getImage()->getOriginalSize();
					if(osz.Width > 0 && osz.Height > 0)
						icW = (irr::s32)((double)icH * osz.Width / osz.Height);
				}
				if(icW > maxIcW) {
					if(icW > 0) icH = (irr::s32)((double)icH * maxIcW / icW);
					icW = maxIcW;
				}
				irr::s32 icX = (cardW - icW) / 2;
				irr::s32 icY = Scale(10);
				if(imgProfileHubIcons[hi])
					imgProfileHubIcons[hi]->setRelativePosition(irr::core::recti(icX, icY, icX + icW, icY + icH));
				irr::s32 txtTop = icY + icH + Scale(6);
				if(stProfileHubTitles[hi])
					stProfileHubTitles[hi]->setRelativePosition(irr::core::recti(Scale(12), txtTop, cardW - Scale(12), txtTop + Scale(22)));
				if(stProfileHubDescs[hi])
					stProfileHubDescs[hi]->setRelativePosition(irr::core::recti(Scale(12), txtTop + Scale(24), cardW - Scale(12), cardH - Scale(46)));
				if(btnProfileHubActions[hi])
					btnProfileHubActions[hi]->setRelativePosition(irr::core::recti(Scale(12), cardH - Scale(40), cardW - Scale(12), cardH - Scale(10)));
			}
		}
	}

	// 4a. Profile Info Sheet (Web-style 6-section layout)
	if(wProfileInfo) {
		wProfileInfo->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stProfInfoTitle, Scale(340), nullptr, nullptr);
		btnProfInfoBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(54);
		const irr::s32 gap = Scale(10);
		const irr::s32 totalW = W - 2 * pad;
		const irr::s32 lW = (totalW * 40) / 100;
		const irr::s32 rX = pad + lW + gap;
		const irr::s32 rW = totalW - lW - gap;
		const irr::s32 availH = std::max<irr::s32>(Scale(380), botY - gridTop);

		pnlProfInfoLeft->setRelativePosition(irr::core::recti(pad, gridTop, pad + lW, gridTop + availH));
		{
			irr::s32 progH = Scale(126);
			irr::s32 topAreaH = std::max<irr::s32>(Scale(190), availH - progH - Scale(22));
			irr::s32 avW = std::min<irr::s32>(Scale(185), (lW * 42) / 100);
			irr::s32 avH = std::min<irr::s32>(Scale(240), topAreaH - Scale(10));
			fitImage(imgProfInfoAvatar, lW - avW / 2 - Scale(14), Scale(14) + (topAreaH - avH) / 2, avW, avH);
			stProfInfoLeftText->setRelativePosition(irr::core::recti(Scale(16), Scale(18), lW - avW - Scale(20), availH - progH - Scale(10)));
			irr::s32 pY = availH - progH;
			irr::s32 barW = lW - Scale(28);
			stProfLvlText->setRelativePosition(irr::core::recti(Scale(14), pY, lW - Scale(14), pY + Scale(38)));
			stProfLvlTrack->setRelativePosition(irr::core::recti(Scale(14), pY + Scale(42), Scale(14) + barW, pY + Scale(50)));
			irr::s32 fw1 = (irr::s32)(barW * std::min(100.0, std::max(0.0, profLvlPct)) / 100.0);
			stProfLvlFill->setRelativePosition(irr::core::recti(0, 0, fw1, Scale(8)));

			stProfCardsText->setRelativePosition(irr::core::recti(Scale(14), pY + Scale(58), lW - Scale(14), pY + Scale(96)));
			stProfCardsTrack->setRelativePosition(irr::core::recti(Scale(14), pY + Scale(100), Scale(14) + barW, pY + Scale(108)));
			irr::s32 fw2 = (irr::s32)(barW * std::min(100.0, std::max(0.0, profCardsPct)) / 100.0);
			stProfCardsFill->setRelativePosition(irr::core::recti(0, 0, fw2, Scale(8)));
		}

		// Right column: 4 stacked rows with generous breathing room
		const irr::s32 hBonus = Scale(78);
		const irr::s32 hAva = Scale(112);
		const irr::s32 hMedClan = Scale(108);
		const irr::s32 hBot = std::max<irr::s32>(Scale(116), availH - hBonus - hAva - hMedClan - 3 * gap);
		irr::s32 ry = gridTop;

		pnlProfBonus->setRelativePosition(irr::core::recti(rX, ry, rX + rW, ry + hBonus));
		stProfBonusTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(8), rW - Scale(12), Scale(28)));
		{
			irr::s32 colW = (rW - Scale(24)) / 3;
			for(int bi = 0; bi < 3; ++bi)
				stProfBonusVals[bi]->setRelativePosition(irr::core::recti(Scale(12) + bi * colW, Scale(32), Scale(12) + (bi + 1) * colW - Scale(6), hBonus - Scale(6)));
		}
		ry += hBonus + gap;

		pnlProfAvaBox->setRelativePosition(irr::core::recti(rX, ry, rX + rW, ry + hAva));
		stProfAvaTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(8), rW - Scale(12), Scale(28)));
		stProfAvaBody->setRelativePosition(irr::core::recti(Scale(12), Scale(32), rW - Scale(12), hAva - Scale(6)));
		ry += hAva + gap;

		irr::s32 halfW = (rW - gap) / 2;
		pnlProfMedBox->setRelativePosition(irr::core::recti(rX, ry, rX + halfW, ry + hMedClan));
		stProfMedTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(8), halfW - Scale(12), Scale(28)));
		stProfMedBody->setRelativePosition(irr::core::recti(Scale(12), Scale(32), halfW - Scale(12), hMedClan - Scale(6)));

		pnlProfClanBox->setRelativePosition(irr::core::recti(rX + halfW + gap, ry, rX + rW, ry + hMedClan));
		stProfClanTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(8), (rW - halfW - gap) - Scale(12), Scale(28)));
		stProfClanBody->setRelativePosition(irr::core::recti(Scale(12), Scale(32), (rW - halfW - gap) - Scale(12), hMedClan - Scale(6)));
		ry += hMedClan + gap;

		pnlProfVipBox->setRelativePosition(irr::core::recti(rX, ry, rX + halfW, ry + hBot));
		stProfVipTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(8), halfW - Scale(12), Scale(28)));
		stProfVipBody->setRelativePosition(irr::core::recti(Scale(12), Scale(32), halfW - Scale(12), hBot - Scale(6)));

		pnlProfDuelsBox->setRelativePosition(irr::core::recti(rX + halfW + gap, ry, rX + rW, ry + hBot));
		stProfDuelsTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(8), (rW - halfW - gap) - Scale(12), Scale(28)));
		stProfDuelsBody->setRelativePosition(irr::core::recti(Scale(12), Scale(32), (rW - halfW - gap) - Scale(12), hBot - Scale(6)));
	}

	// 4b. Profile Medals (5x2 grid)
	if(wProfileMedals) {
		wProfileMedals->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stProfMedalsTitle, Scale(340), nullptr, nullptr);
		btnProfMedalsBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(10);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 cardH = std::max<irr::s32>(Scale(150), (gridBot - gridTop - gap) / 2);
		for(int i = 0; i < 10; ++i) {
			int row = i / 5;
			int col = i % 5;
			irr::s32 cx = pad + col * (cardW + gap);
			irr::s32 cy = gridTop + row * (cardH + gap);
			if(wMedalCards[i]) {
				wMedalCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 icH = cardH - Scale(84);
				fitImage(imgMedalIcons[i], cardW / 2, Scale(6), cardW - Scale(16), icH);
				if(stMedalTitles[i]) stMedalTitles[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(76), cardW - Scale(8), cardH - Scale(54)));
				if(stMedalStats[i]) stMedalStats[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(54), cardW - Scale(8), cardH - Scale(36)));
				irr::s32 halfB = (cardW - Scale(22)) / 2;
				if(stMedalOrigin[i]) stMedalOrigin[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(34), Scale(8) + halfB, cardH - Scale(8)));
				if(stMedalActiveBadge[i]) stMedalActiveBadge[i]->setRelativePosition(irr::core::recti(Scale(14) + halfB, cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
				if(btnMedalHighlight[i]) btnMedalHighlight[i]->setRelativePosition(irr::core::recti(Scale(14) + halfB, cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
			}
		}
		const irr::s32 pageW = Scale(240);
		const irr::s32 btnW = Scale(110);
		irr::s32 py = botY - pageBarH;
		if(stMedalsPage) stMedalsPage->setRelativePosition(irr::core::recti((W - pageW) / 2, py, (W + pageW) / 2, botY));
		if(btnMedalsPrev) btnMedalsPrev->setRelativePosition(irr::core::recti((W - pageW) / 2 - btnW - Scale(10), py, (W - pageW) / 2 - Scale(10), botY));
		if(btnMedalsNext) btnMedalsNext->setRelativePosition(irr::core::recti((W + pageW) / 2 + Scale(10), py, (W + pageW) / 2 + btnW + Scale(10), botY));
	}

	// 4c. Profile Avatars
	// 4c. Profile Avatars (5x2 grid)
	if(wProfileAvatars) {
		wProfileAvatars->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stProfileAvaTitle, Scale(210), btnMyAvaHelp, stProfileAvaBanner);
		btnProfileAvatarsBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(10);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 cardH = std::max<irr::s32>(Scale(150), (gridBot - gridTop - gap) / 2);
		for(int i = 0; i < 10; ++i) {
			int row = i / 5;
			int col = i % 5;
			irr::s32 cx = pad + col * (cardW + gap);
			irr::s32 cy = gridTop + row * (cardH + gap);
			if(wMyAvaCards[i]) {
				wMyAvaCards[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 icH = cardH - Scale(84);
				fitImage(imgMyAvaIcons[i], cardW / 2, Scale(6), cardW - Scale(16), icH);
				if(stMyAvaTitles[i]) stMyAvaTitles[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(76), cardW - Scale(8), cardH - Scale(54)));
				if(stMyAvaStats[i]) stMyAvaStats[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(54), cardW - Scale(8), cardH - Scale(36)));
				irr::s32 halfB = (cardW - Scale(22)) / 2;
				if(stMyAvaOrigin[i]) stMyAvaOrigin[i]->setRelativePosition(irr::core::recti(Scale(8), cardH - Scale(34), Scale(8) + halfB, cardH - Scale(8)));
				if(stMyAvaActiveBadge[i]) stMyAvaActiveBadge[i]->setRelativePosition(irr::core::recti(Scale(14) + halfB, cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
				if(btnMyAvaActivate[i]) btnMyAvaActivate[i]->setRelativePosition(irr::core::recti(Scale(14) + halfB, cardH - Scale(34), cardW - Scale(8), cardH - Scale(8)));
			}
		}
		const irr::s32 pageW = Scale(240);
		const irr::s32 btnW = Scale(110);
		irr::s32 py = botY - pageBarH;
		if(stMyAvaPage) stMyAvaPage->setRelativePosition(irr::core::recti((W - pageW) / 2, py, (W + pageW) / 2, botY));
		if(btnMyAvaPrev) btnMyAvaPrev->setRelativePosition(irr::core::recti((W - pageW) / 2 - btnW - Scale(10), py, (W - pageW) / 2 - Scale(10), botY));
		if(btnMyAvaNext) btnMyAvaNext->setRelativePosition(irr::core::recti((W + pageW) / 2 + Scale(10), py, (W + pageW) / 2 + btnW + Scale(10), botY));
	}

	if(wMyAvaHelpModal) {
		irr::s32 mw = std::min<irr::s32>(Scale(650), W - Scale(40));
		irr::s32 mh = Scale(320);
		irr::s32 mx = (W - mw) / 2;
		irr::s32 my = (H - mh) / 2;
		wMyAvaHelpModal->setRelativePosition(irr::core::recti(mx, my, mx + mw, my + mh));
		if(stMyAvaHelpText) stMyAvaHelpText->setRelativePosition(irr::core::recti(Scale(20), Scale(36), mw - Scale(20), mh - Scale(50)));
		if(btnMyAvaHelpClose) btnMyAvaHelpClose->setRelativePosition(irr::core::recti(mw / 2 - Scale(70), mh - Scale(44), mw / 2 + Scale(70), mh - Scale(12)));
	}

	// 4c. Events Hub (2-card layout matching Store Hub card dimensions)
	if(wEventsHub) {
		wEventsHub->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stEventsHubTitle, Scale(340), btnEventsHubHelp, stEventsHubDesc);
		btnEventsHubBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 gridBot = botY - pageBarH - Scale(12);
		const irr::s32 gap = Scale(12);
		const irr::s32 cardW = (W - 2 * pad - 4 * gap) / 5;
		const irr::s32 availH = std::max<irr::s32>(Scale(250), gridBot - gridTop);
		const irr::s32 cardH = std::min<irr::s32>(Scale(520), availH);
		const irr::s32 cy = gridTop + (availH - cardH) / 2;
		const irr::s32 startX = (W - (3 * cardW + 2 * gap)) / 2;

		for(int i = 0; i < 3; ++i) {
			irr::s32 cx = startX + i * (cardW + gap);
			if(wEventsHubCard[i]) {
				wEventsHubCard[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				irr::s32 btnH = Scale(34);
				irr::s32 by = cardH - btnH - Scale(14);
				if(btnEventsHubCardAction[i])
					btnEventsHubCardAction[i]->setRelativePosition(irr::core::recti(Scale(12), by, cardW - Scale(12), by + btnH));
				irr::s32 dy = by - Scale(126);
				if(stEventsHubCardDesc[i])
					stEventsHubCardDesc[i]->setRelativePosition(irr::core::recti(Scale(12), dy, cardW - Scale(12), by - Scale(18)));
				irr::s32 ty = dy - Scale(28);
				if(stEventsHubCardTitle[i])
					stEventsHubCardTitle[i]->setRelativePosition(irr::core::recti(Scale(12), ty, cardW - Scale(12), dy - Scale(4)));
				irr::s32 icH = std::max<irr::s32>(Scale(80), ty - Scale(24));
				fitImage(imgEventsHubIcon[i], cardW / 2, Scale(12), cardW - Scale(30), icH);
			}
		}
	}

	if(wAttendanceEvent) {
		wAttendanceEvent->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stAttendanceTitle, Scale(280), btnAttendanceHelp, stAttendanceDesc);
		if(stAttendanceStatus) stAttendanceStatus->setRelativePosition(irr::core::recti(W - pad - Scale(420), topY + Scale(50), W - pad, topY + Scale(70)));
		if(btnAttendanceBack) btnAttendanceBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		const irr::s32 gridTop = topY + Scale(76);
		const irr::s32 gridBot = botY - Scale(8);
		const irr::s32 gapX = Scale(10);
		const irr::s32 gapY = Scale(8);
		const irr::s32 cardW = (W - 2 * pad - 4 * gapX) / 5;
		const irr::s32 cardH = (gridBot - gridTop - 2 * gapY) / 3;
		for(int i = 0; i < 15; ++i) {
			int col = i % 5;
			int row = i / 5;
			irr::s32 cx = pad + col * (cardW + gapX);
			irr::s32 cy = gridTop + row * (cardH + gapY);
			if(wAttendanceDayCard[i]) {
				wAttendanceDayCard[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cardW, cy + cardH));
				if(stAttendanceDayNum[i]) stAttendanceDayNum[i]->setRelativePosition(irr::core::recti(Scale(8), Scale(5), cardW - Scale(8), Scale(22)));
				irr::s32 btnH = Scale(26);
				irr::s32 by = cardH - btnH - Scale(7);
				if(btnAttendanceDayClaim[i]) btnAttendanceDayClaim[i]->setRelativePosition(irr::core::recti(Scale(8), by, cardW - Scale(8), by + btnH));
				if(stAttendanceDayReq[i]) stAttendanceDayReq[i]->setRelativePosition(irr::core::recti(Scale(6), by - Scale(18), cardW - Scale(6), by - Scale(2)));
				if(stAttendanceDayReward[i]) stAttendanceDayReward[i]->setRelativePosition(irr::core::recti(Scale(6), by - Scale(38), cardW - Scale(6), by - Scale(18)));
				irr::s32 availImgH = std::max<irr::s32>(Scale(40), (by - Scale(42)) - Scale(24));
				irr::s32 iconSz = std::min<irr::s32>(Scale(76), availImgH);
				irr::s32 iy = Scale(24) + (availImgH - iconSz) / 2;
				if(imgAttendanceDayIcon[i]) {
					irr::s32 iw = (attendanceCardCodes[i] > 0) ? (iconSz * 68 / 100) : iconSz;
					if(attendanceCardCodes[i] == 0) {
						if(auto tex = imgAttendanceDayIcon[i]->getImage()) {
							auto sz = tex->getOriginalSize();
							if(sz.Height > 0) iw = std::min<irr::s32>(cardW - Scale(18), (irr::s32)(iconSz * sz.Width / sz.Height));
						}
					}
					imgAttendanceDayIcon[i]->setRelativePosition(irr::core::recti((cardW - iw) / 2, iy, (cardW + iw) / 2, iy + iconSz));
				}
			}
		}
	}

	if(wOrbsEvent) {
		wOrbsEvent->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stOrbsTitle, Scale(370), btnOrbsHelp, stOrbsDesc);
		btnOrbsBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));
		stOrbsStatus->setRelativePosition(irr::core::recti(W - pad - Scale(395), topY + Scale(6), W - pad - Scale(178), topY + Scale(32)));

		const irr::s32 contentTop = topY + Scale(64);
		const irr::s32 contentH = std::max<irr::s32>(Scale(320), botY - contentTop);
		const irr::s32 leftW = ((W - 2 * pad - Scale(16)) * 60) / 100;
		const irr::s32 rightX = pad + leftW + Scale(16);
		const irr::s32 rightW = W - pad - rightX;

		const irr::s32 oGap = Scale(10);
		const irr::s32 ocW = (leftW - 2 * oGap) / 3;
		const irr::s32 ocH = (contentH - 2 * oGap) / 3;
		for(int i = 0; i < 9; ++i) {
			int r = i / 3, c = i % 3;
			irr::s32 x = pad + c * (ocW + oGap);
			irr::s32 y = contentTop + r * (ocH + oGap);
			if(wOrbCards[i]) {
				wOrbCards[i]->setRelativePosition(irr::core::recti(x, y, x + ocW, y + ocH));
				irr::s32 icSz = std::max<irr::s32>(Scale(32), std::min<irr::s32>(ocW / 2, ocH - Scale(56)));
				if(imgOrbIcons[i]) imgOrbIcons[i]->setRelativePosition(irr::core::recti((ocW - icSz) / 2, Scale(6), (ocW + icSz) / 2, Scale(6) + icSz));
				if(stOrbNames[i]) stOrbNames[i]->setRelativePosition(irr::core::recti(Scale(4), Scale(8) + icSz, ocW - Scale(4), Scale(24) + icSz));
				if(stOrbCounts[i]) stOrbCounts[i]->setRelativePosition(irr::core::recti(Scale(4), Scale(24) + icSz, ocW - Scale(4), Scale(40) + icSz));
				if(btnOrbSelect[i]) btnOrbSelect[i]->setRelativePosition(irr::core::recti(Scale(10), ocH - Scale(28), ocW - Scale(10), ocH - Scale(6)));
			}
		}

		if(pnlOrbsRight) {
			pnlOrbsRight->setRelativePosition(irr::core::recti(rightX, contentTop, rightX + rightW, contentTop + contentH));
			if(stOrbsSelInfo) stOrbsSelInfo->setRelativePosition(irr::core::recti(Scale(14), Scale(12), rightW - Scale(14), Scale(58)));
			irr::s32 ry = Scale(64);
			for(int r = 0; r < 5; ++r) {
				if(btnOrbRarities[r]) btnOrbRarities[r]->setRelativePosition(irr::core::recti(Scale(14), ry, rightW - Scale(14), ry + Scale(28)));
				ry += Scale(33);
			}
			if(btnOrbsExchange) btnOrbsExchange->setRelativePosition(irr::core::recti(Scale(14), ry + Scale(6), rightW - Scale(14), ry + Scale(40)));
			irr::s32 prevY = ry + Scale(50);
			irr::s32 cardH = std::max<irr::s32>(Scale(60), contentH - prevY - Scale(12));
			irr::s32 cardW = (cardH * 177) / 254;
			if(imgOrbRewardCard) imgOrbRewardCard->setRelativePosition(irr::core::recti(Scale(14), prevY, Scale(14) + cardW, prevY + cardH));
			if(stOrbRewardInfo) stOrbRewardInfo->setRelativePosition(irr::core::recti(Scale(22) + cardW, prevY, rightW - Scale(14), prevY + cardH));
		}
	}

	// 4d. Events / Dedicated Rompecabezas
	if(wEventsMenu) {
		wEventsMenu->setRelativePosition(irr::core::recti(0, 0, W, H));

		placeHeaderHelp(stEventsMenuTitle, Scale(450), btnEventsMenuHelp, stEventsMenuDesc);
		btnEventsBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 barY = topY + Scale(64);
		// Top Event Selector Bar
		stEventsSelectLabel->setRelativePosition(irr::core::recti(pad, barY + Scale(4), pad + Scale(58), barY + Scale(34)));
		cbEventsSelect->setRelativePosition(irr::core::recti(pad + Scale(60), barY + Scale(2), pad + Scale(340), barY + Scale(34)));
		stEventsStatusBadge->setRelativePosition(irr::core::recti(pad + Scale(348), barY + Scale(4), pad + Scale(425), barY + Scale(34)));
		stEventsDates->setRelativePosition(irr::core::recti(pad + Scale(435), barY + Scale(6), W - pad, barY + Scale(32)));

		const irr::s32 contentTop = barY + Scale(40);
		const irr::s32 contentBot = botY;
		const irr::s32 gap = Scale(12);
		const irr::s32 totalW = W - 2 * pad;
		const irr::s32 leftW = (totalW - gap) * 60 / 100;
		const irr::s32 rightW = totalW - gap - leftW;

		// Left Panel: Puzzle Board
		if(pnlEventsLeft) {
			pnlEventsLeft->setRelativePosition(irr::core::recti(pad, contentTop, pad + leftW, contentBot));
			stEventsPuzzleTitle->setRelativePosition(irr::core::recti(Scale(14), Scale(6), leftW - Scale(220), Scale(28)));
			stEventsProgress->setRelativePosition(irr::core::recti(leftW - Scale(220), Scale(6), leftW - Scale(14), Scale(28)));

			const irr::s32 panelH = contentBot - contentTop;
			const irr::s32 actH = Scale(62);
			const irr::s32 availGridH = panelH - Scale(32) - actH - Scale(10);
			const irr::s32 availGridW = leftW - Scale(24);
			// 5 cols x 4 rows aspect ratio 1375 / 768 (~1.79)
			irr::s32 boardW = availGridW;
			irr::s32 boardH = (boardW * 768) / 1375;
			if(boardH > availGridH) {
				boardH = availGridH;
				boardW = (boardH * 1375) / 768;
			}
			irr::s32 boardX = (leftW - boardW) / 2;
			irr::s32 boardY = Scale(32) + (availGridH - boardH) / 2;
			if(pnlPuzzleBoardWrap) {
				pnlPuzzleBoardWrap->setRelativePosition(irr::core::recti(boardX, boardY, boardX + boardW, boardY + boardH));
				irr::s32 cellW = boardW / 5;
				irr::s32 cellH = boardH / 4;
				for(int i = 0; i < 20; ++i) {
					int r = i / 5;
					int c = i % 5;
					irr::s32 cx = c * cellW;
					irr::s32 cy = r * cellH;
					if(pnlPieceCells[i]) {
						pnlPieceCells[i]->setRelativePosition(irr::core::recti(cx, cy, cx + cellW, cy + cellH));
						if(imgPuzzleCells[i])
							imgPuzzleCells[i]->setRelativePosition(irr::core::recti(0, 0, cellW, cellH));
						if(stPieceNums[i])
							stPieceNums[i]->setRelativePosition(irr::core::recti(Scale(2), Scale(2), Scale(28), Scale(18)));
						if(stPieceQtys[i])
							stPieceQtys[i]->setRelativePosition(irr::core::recti(cellW - Scale(28), cellH - Scale(18), cellW - Scale(2), cellH - Scale(2)));
					}
				}
			}

			irr::s32 actY = boardY + boardH + Scale(8);
			irr::s32 btnW = (leftW - Scale(38)) / 2;
			if(btnEventsClaimTop) btnEventsClaimTop->setRelativePosition(irr::core::recti(Scale(14), actY, Scale(14) + btnW, actY + Scale(32)));
			if(btnEventsExchange) btnEventsExchange->setRelativePosition(irr::core::recti(Scale(24) + btnW, actY, leftW - Scale(14), actY + Scale(32)));
			if(stEventsHint) stEventsHint->setRelativePosition(irr::core::recti(Scale(14), actY + Scale(34), leftW - Scale(14), actY + Scale(58)));
		}

		// Right Panel: Top 10
		if(pnlEventsRight) {
			irr::s32 rx = pad + leftW + gap;
			pnlEventsRight->setRelativePosition(irr::core::recti(rx, contentTop, rx + rightW, contentBot));
			stEventsTopTitle->setRelativePosition(irr::core::recti(Scale(12), Scale(6), rightW - Scale(12), Scale(28)));

			irr::s32 thY = Scale(32);
			irr::s32 posW = Scale(28);
			irr::s32 userW = Scale(105);
			irr::s32 prizeW = rightW - Scale(24) - posW - userW;
			if(stTop10HeaderPos) stTop10HeaderPos->setRelativePosition(irr::core::recti(Scale(12), thY, Scale(12) + posW, thY + Scale(20)));
			if(stTop10HeaderPrize) stTop10HeaderPrize->setRelativePosition(irr::core::recti(Scale(12) + posW, thY, Scale(12) + posW + prizeW, thY + Scale(20)));
			if(stTop10HeaderUser) stTop10HeaderUser->setRelativePosition(irr::core::recti(rightW - Scale(12) - userW, thY, rightW - Scale(12), thY + Scale(20)));

			irr::s32 rowTop = thY + Scale(22);
			irr::s32 rowH = ((contentBot - contentTop) - rowTop - Scale(10)) / 10;
			for(int r = 0; r < 10; ++r) {
				irr::s32 ry = rowTop + r * rowH;
				if(stTop10RowPos[r]) stTop10RowPos[r]->setRelativePosition(irr::core::recti(Scale(12), ry, Scale(12) + posW, ry + rowH - 1));
				if(stTop10RowPrize[r]) stTop10RowPrize[r]->setRelativePosition(irr::core::recti(Scale(12) + posW, ry, Scale(12) + posW + prizeW, ry + rowH - 1));
				if(stTop10RowUser[r]) stTop10RowUser[r]->setRelativePosition(irr::core::recti(rightW - Scale(12) - userW, ry, rightW - Scale(12), ry + rowH - 1));
			}
		}
	}

	// 4e. Clans (Full-screen table canvas with pagination matching web reference)
	if(wClansMenu) {
		wClansMenu->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stClansTitle, Scale(340), btnClansHelp, stClansDesc);

		irr::s32 btnGap = Scale(8);
		irr::s32 rxRight = W - pad;
		auto fitBtnW = [&](irr::gui::IGUIButton* b, irr::s32 minW) -> irr::s32 {
			if(!b) return minW;
			auto* f = loginCardDescFont ? loginCardDescFont : guiFont;
			irr::s32 tw = f ? (irr::s32)f->getDimension(b->getText()).Width + Scale(28) : minW;
			return std::max(minW, tw);
		};
		if(btnClansBack) {
			irr::s32 bw = fitBtnW(btnClansBack, Scale(120));
			btnClansBack->setRelativePosition(irr::core::recti(rxRight - bw, topY + Scale(2), rxRight, topY + Scale(36)));
			rxRight -= bw + btnGap;
		}
		if(btnClanCreateOpen) {
			irr::s32 bw = fitBtnW(btnClanCreateOpen, Scale(105));
			btnClanCreateOpen->setRelativePosition(irr::core::recti(rxRight - bw, topY + Scale(2), rxRight, topY + Scale(36)));
			rxRight -= bw + btnGap;
		}
		if(btnClanMyClan) {
			irr::s32 bw = fitBtnW(btnClanMyClan, Scale(90));
			btnClanMyClan->setRelativePosition(irr::core::recti(rxRight - bw, topY + Scale(2), rxRight, topY + Scale(36)));
		}

		irr::s32 searchTop = topY + Scale(64);
		if(ebClanSearch && btnClanSearch) {
			irr::s32 sw = std::min(Scale(340), W - 2 * pad - Scale(90));
			ebClanSearch->setRelativePosition(irr::core::recti(pad, searchTop, pad + sw, searchTop + Scale(32)));
			btnClanSearch->setRelativePosition(irr::core::recti(pad + sw + Scale(8), searchTop, pad + sw + Scale(8) + Scale(80), searchTop + Scale(32)));
		}

		const irr::s32 gridTop = searchTop + Scale(40);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 tableH = botY - gridTop - pageBarH - Scale(8);
		if(pnlClansTable) {
			pnlClansTable->setRelativePosition(irr::core::recti(pad, gridTop, W - pad, gridTop + tableH));

			const irr::s32 tw = W - 2 * pad;
			const irr::s32 duelsW = Scale(155);
			const irr::s32 levelW = Scale(148);
			const irr::s32 memW = Scale(78);
			const irr::s32 minLvlW = Scale(80);
			const irr::s32 bonusW = Scale(96);
			const irr::s32 actionsW = Scale(190);
			const irr::s32 clanNameW = std::max(Scale(140), tw - duelsW - levelW - memW - minLvlW - bonusW - actionsW - Scale(24));

			irr::s32 x0 = Scale(10);
			irr::s32 xd = x0 + clanNameW;
			irr::s32 x1 = xd + duelsW;
			irr::s32 x2 = x1 + levelW;
			irr::s32 x3 = x2 + memW;
			irr::s32 x4 = x3 + minLvlW;
			irr::s32 x5 = x4 + bonusW;

			irr::s32 thY = Scale(8);
			irr::s32 thH = Scale(22);
			if(thClanColClan) thClanColClan->setRelativePosition(irr::core::recti(x0, thY, xd - 4, thY + thH));
			if(thClanColDuels) thClanColDuels->setRelativePosition(irr::core::recti(xd, thY, x1 - 4, thY + thH));
			if(thClanColLevel) thClanColLevel->setRelativePosition(irr::core::recti(x1, thY, x2 - 4, thY + thH));
			if(thClanColMembers) thClanColMembers->setRelativePosition(irr::core::recti(x2, thY, x3 - 4, thY + thH));
			if(thClanColMinLevel) thClanColMinLevel->setRelativePosition(irr::core::recti(x3, thY, x4 - 4, thY + thH));
			if(thClanColBonus) thClanColBonus->setRelativePosition(irr::core::recti(x4, thY, x5 - 4, thY + thH));
			if(thClanColActions) thClanColActions->setRelativePosition(irr::core::recti(x5, thY, tw - Scale(10), thY + thH));

			irr::s32 rowsStartY = thY + thH + Scale(6);
			irr::s32 availH = tableH - rowsStartY - Scale(6);
			irr::s32 rowH = std::max(Scale(38), availH / 6);

			for(int r = 0; r < 6; ++r) {
				irr::s32 ry = rowsStartY + r * rowH;
				if(stClanRowName[r]) stClanRowName[r]->setRelativePosition(irr::core::recti(x0, ry + Scale(2), xd - 4, ry + rowH - 2));
				if(stClanRowDuels[r]) stClanRowDuels[r]->setRelativePosition(irr::core::recti(xd, ry + Scale(2), x1 - 4, ry + rowH - 2));
				if(stClanRowLevel[r]) stClanRowLevel[r]->setRelativePosition(irr::core::recti(x1, ry + Scale(2), x2 - 4, ry + rowH - 2));
				if(stClanRowMembers[r]) stClanRowMembers[r]->setRelativePosition(irr::core::recti(x2, ry + Scale(2), x3 - 4, ry + rowH - 2));
				if(stClanRowMinLevel[r]) stClanRowMinLevel[r]->setRelativePosition(irr::core::recti(x3, ry + Scale(2), x4 - 4, ry + rowH - 2));
				if(stClanRowBonus[r]) stClanRowBonus[r]->setRelativePosition(irr::core::recti(x4, ry + Scale(2), x5 - 4, ry + rowH - 2));

				irr::s32 btnRowW = Scale(85);
				irr::s32 btnRowH = std::min(Scale(30), rowH - 4);
				irr::s32 by = ry + (rowH - btnRowH) / 2;
				if(btnClanRowView[r]) btnClanRowView[r]->setRelativePosition(irr::core::recti(x5, by, x5 + btnRowW, by + btnRowH));
				if(btnClanRowReq[r]) btnClanRowReq[r]->setRelativePosition(irr::core::recti(x5 + btnRowW + Scale(8), by, x5 + 2 * btnRowW + Scale(8), by + btnRowH));
			}
		}

		irr::s32 botBarY = botY - pageBarH;
		if(stClansTotal) stClansTotal->setRelativePosition(irr::core::recti(pad, botBarY + Scale(4), pad + Scale(200), botBarY + pageBarH));
		const irr::s32 pageW = Scale(130);
		const irr::s32 btnPW = Scale(110);
		if(btnClansPrev) btnClansPrev->setRelativePosition(irr::core::recti((W - pageW) / 2 - btnPW - Scale(8), botBarY, (W - pageW) / 2 - Scale(8), botY));
		if(stClansPage) stClansPage->setRelativePosition(irr::core::recti((W - pageW) / 2, botBarY, (W + pageW) / 2, botY));
		if(btnClansNext) btnClansNext->setRelativePosition(irr::core::recti((W + pageW) / 2 + Scale(8), botBarY, (W + pageW) / 2 + btnPW + Scale(8), botY));

		if(pnlClanCreate) {
			irr::s32 cw = Scale(440), ch = Scale(292);
			pnlClanCreate->setRelativePosition(irr::core::recti((W - cw) / 2, (H - ch) / 2, (W + cw) / 2, (H + ch) / 2));
		}
	}

	// 4e-bis. Clan Detail (Dedicated screen matching web reference)
	if(wClanDetail) {
		wClanDetail->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stClanDetailTitle, Scale(340), nullptr, stClanDetailDesc);

		auto fitBtnW2 = [&](irr::gui::IGUIButton* b, irr::s32 minW) -> irr::s32 {
			if(!b) return minW;
			auto* f = loginCardDescFont ? loginCardDescFont : guiFont;
			irr::s32 tw = f ? (irr::s32)f->getDimension(b->getText()).Width + Scale(28) : minW;
			return std::max(minW, tw);
		};
		irr::s32 rxRight = W - pad;
		if(btnClanDetailBack) {
			irr::s32 bw = fitBtnW2(btnClanDetailBack, Scale(120));
			btnClanDetailBack->setRelativePosition(irr::core::recti(rxRight - bw, topY + Scale(2), rxRight, topY + Scale(36)));
			rxRight -= bw + Scale(8);
		}
		if(btnClanDetailLeave) {
			irr::s32 bw = fitBtnW2(btnClanDetailLeave, Scale(120));
			btnClanDetailLeave->setRelativePosition(irr::core::recti(rxRight - bw, topY + Scale(2), rxRight, topY + Scale(36)));
			rxRight -= bw + Scale(8);
		}
		if(btnClanDetailRequest) {
			irr::s32 bw = fitBtnW2(btnClanDetailRequest, Scale(120));
			btnClanDetailRequest->setRelativePosition(irr::core::recti(rxRight - bw, topY + Scale(2), rxRight, topY + Scale(36)));
		}

		irr::s32 curY = topY + Scale(58);
		irr::s32 sumH = Scale(96);
		if(pnlClanSummary) {
			pnlClanSummary->setRelativePosition(irr::core::recti(pad, curY, W - pad, curY + sumH));
			stClanDetailName->setRelativePosition(irr::core::recti(Scale(14), Scale(10), W - 2 * pad - Scale(290), Scale(34)));
			stClanDetailBadges->setRelativePosition(irr::core::recti(W - 2 * pad - Scale(280), Scale(10), W - 2 * pad - Scale(14), Scale(34)));
			stClanDetailSummary->setRelativePosition(irr::core::recti(Scale(14), Scale(36), W - 2 * pad - Scale(14), Scale(58)));
			stClanDetailBonuses->setRelativePosition(irr::core::recti(Scale(14), Scale(60), (W - 2 * pad) * 38 / 100, Scale(82)));
			stClanDetailExpInfo->setRelativePosition(irr::core::recti((W - 2 * pad) * 38 / 100, Scale(60), W - 2 * pad - Scale(14), Scale(82)));
		}
		curY += sumH + Scale(10);

		// If requests table is visible
		if(pnlClanRequestsTable && pnlClanRequestsTable->isVisible()) {
			irr::s32 reqH = Scale(90);
			pnlClanRequestsTable->setRelativePosition(irr::core::recti(pad, curY, W - pad, curY + reqH));
			stClanRequestsTitle->setRelativePosition(irr::core::recti(Scale(14), Scale(6), Scale(250), Scale(26)));
			stClanNoRequests->setRelativePosition(irr::core::recti(Scale(14), Scale(30), Scale(350), Scale(52)));

			irr::s32 rw = (W - 2 * pad - Scale(28)) / 2;
			for(int i = 0; i < 4; ++i) {
				irr::s32 rx = Scale(14) + (i % 2) * rw;
				irr::s32 ry = Scale(28) + (i / 2) * Scale(28);
				if(stClanReqUser[i]) stClanReqUser[i]->setRelativePosition(irr::core::recti(rx, ry, rx + rw - Scale(150), ry + Scale(24)));
				if(btnClanReqAccept[i]) btnClanReqAccept[i]->setRelativePosition(irr::core::recti(rx + rw - Scale(145), ry, rx + rw - Scale(75), ry + Scale(24)));
				if(btnClanReqReject[i]) btnClanReqReject[i]->setRelativePosition(irr::core::recti(rx + rw - Scale(70), ry, rx + rw, ry + Scale(24)));
			}
			curY += reqH + Scale(10);
		}

		// Members table
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 memTableH = botY - curY - pageBarH - Scale(8);
		if(pnlClanMembersTable) {
			pnlClanMembersTable->setRelativePosition(irr::core::recti(pad, curY, W - pad, curY + memTableH));
			stClanMembersTitle->setRelativePosition(irr::core::recti(Scale(14), Scale(6), Scale(250), Scale(26)));

			const irr::s32 tw = W - 2 * pad;
			const irr::s32 roleW = Scale(100);
			const irr::s32 lvlW = Scale(75);
			const irr::s32 expW = Scale(110);
			const irr::s32 dateW = Scale(100);
			const irr::s32 actW = Scale(95);
			const irr::s32 userW = std::max(Scale(120), tw - roleW - lvlW - expW - dateW - actW - Scale(28));

			irr::s32 x0 = Scale(14);
			irr::s32 x1 = x0 + userW;
			irr::s32 x2 = x1 + roleW;
			irr::s32 x3 = x2 + lvlW;
			irr::s32 x4 = x3 + expW;
			irr::s32 x5 = x4 + dateW;

			irr::s32 thY = Scale(28);
			irr::s32 thH = Scale(20);
			if(thClanMemUser) thClanMemUser->setRelativePosition(irr::core::recti(x0, thY, x1 - 4, thY + thH));
			if(thClanMemRole) thClanMemRole->setRelativePosition(irr::core::recti(x1, thY, x2 - 4, thY + thH));
			if(thClanMemLevel) thClanMemLevel->setRelativePosition(irr::core::recti(x2, thY, x3 - 4, thY + thH));
			if(thClanMemExp) thClanMemExp->setRelativePosition(irr::core::recti(x3, thY, x4 - 4, thY + thH));
			if(thClanMemDate) thClanMemDate->setRelativePosition(irr::core::recti(x4, thY, x5 - 4, thY + thH));
			if(thClanMemAction) thClanMemAction->setRelativePosition(irr::core::recti(x5, thY, tw - Scale(14), thY + thH));

			irr::s32 rowsStartY = thY + thH + Scale(4);
			irr::s32 availH = memTableH - rowsStartY - Scale(4);
			irr::s32 rowH = std::max(Scale(28), availH / 6);

			for(int r = 0; r < 6; ++r) {
				irr::s32 ry = rowsStartY + r * rowH;
				if(stClanMemUser[r]) stClanMemUser[r]->setRelativePosition(irr::core::recti(x0, ry, x1 - 4, ry + rowH - 2));
				if(stClanMemRole[r]) stClanMemRole[r]->setRelativePosition(irr::core::recti(x1, ry, x2 - 4, ry + rowH - 2));
				if(stClanMemLevel[r]) stClanMemLevel[r]->setRelativePosition(irr::core::recti(x2, ry, x3 - 4, ry + rowH - 2));
				if(stClanMemExp[r]) stClanMemExp[r]->setRelativePosition(irr::core::recti(x3, ry, x4 - 4, ry + rowH - 2));
				if(stClanMemDate[r]) stClanMemDate[r]->setRelativePosition(irr::core::recti(x4, ry, x5 - 4, ry + rowH - 2));
				if(btnClanMemKick[r]) {
					irr::s32 btnH = std::min(Scale(24), rowH - 2);
					btnClanMemKick[r]->setRelativePosition(irr::core::recti(x5, ry + (rowH - btnH) / 2, x5 + Scale(75), ry + (rowH - btnH) / 2 + btnH));
				}
			}
		}

		irr::s32 botBarY = botY - pageBarH;
		if(stClanMemTotal) stClanMemTotal->setRelativePosition(irr::core::recti(pad, botBarY + Scale(4), pad + Scale(200), botBarY + pageBarH));
		const irr::s32 pageW = Scale(130);
		const irr::s32 btnPW = Scale(110);
		if(btnClanMemPrev) btnClanMemPrev->setRelativePosition(irr::core::recti((W - pageW) / 2 - btnPW - Scale(8), botBarY, (W - pageW) / 2 - Scale(8), botY));
		if(stClanMemPage) stClanMemPage->setRelativePosition(irr::core::recti((W - pageW) / 2, botBarY, (W + pageW) / 2, botY));
		if(btnClanMemNext) btnClanMemNext->setRelativePosition(irr::core::recti((W + pageW) / 2 + Scale(8), botBarY, (W + pageW) / 2 + btnPW + Scale(8), botY));
	}

	// 5. Mailbox (Full-screen table canvas with pagination)
	if(wMailbox) {
		wMailbox->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stMailboxTitle, Scale(455), btnMailboxHelp, stMailboxDesc);
		btnMailboxBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(64);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 tableH = botY - gridTop - pageBarH - Scale(12);
		if(pnlMailboxTable) {
			pnlMailboxTable->setRelativePosition(irr::core::recti(pad, gridTop, W - pad, gridTop + tableH));

			const irr::s32 tw = W - 2 * pad;
			const irr::s32 statusW = Scale(95);
			const irr::s32 originW = Scale(75);
			const irr::s32 dateW = Scale(85);
			const irr::s32 actionsW = Scale(155);
			const irr::s32 remainingW = tw - statusW - originW - dateW - actionsW - Scale(24);
			const irr::s32 itemW = remainingW * 35 / 100;
			const irr::s32 detailW = remainingW - itemW;

			irr::s32 x0 = Scale(10);
			irr::s32 x1 = x0 + statusW;
			irr::s32 x2 = x1 + itemW;
			irr::s32 x3 = x2 + detailW;
			irr::s32 x4 = x3 + originW;
			irr::s32 x5 = x4 + dateW;

			// Headers
			const irr::s32 thH = Scale(24);
			if(thMbStatus) thMbStatus->setRelativePosition(irr::core::recti(x0, Scale(6), x1 - Scale(6), Scale(6) + thH));
			if(thMbItem) thMbItem->setRelativePosition(irr::core::recti(x1, Scale(6), x2 - Scale(6), Scale(6) + thH));
			if(thMbDetail) thMbDetail->setRelativePosition(irr::core::recti(x2, Scale(6), x3 - Scale(6), Scale(6) + thH));
			if(thMbOrigin) thMbOrigin->setRelativePosition(irr::core::recti(x3, Scale(6), x4 - Scale(6), Scale(6) + thH));
			if(thMbDate) thMbDate->setRelativePosition(irr::core::recti(x4, Scale(6), x5 - Scale(6), Scale(6) + thH));
			if(thMbActions) thMbActions->setRelativePosition(irr::core::recti(x5, Scale(6), tw - Scale(10), Scale(6) + thH));

			// Rows
			irr::s32 rowTop = Scale(6) + thH + Scale(4);
			irr::s32 rowH = (tableH - rowTop - Scale(6)) / 8;
			for(int r = 0; r < 8; ++r) {
				irr::s32 ry = rowTop + r * rowH;
				if(pnlMbRow[r]) {
					pnlMbRow[r]->setRelativePosition(irr::core::recti(Scale(4), ry, tw - Scale(4), ry + rowH - Scale(2)));
					irr::s32 innerH = rowH - Scale(2);
					irr::s32 midY = (innerH - Scale(20)) / 2;
					if(stMbRowStatus[r]) stMbRowStatus[r]->setRelativePosition(irr::core::recti(x0 - Scale(4), midY, x1 - Scale(10), midY + Scale(20)));
					if(stMbRowItem[r]) stMbRowItem[r]->setRelativePosition(irr::core::recti(x1 - Scale(4), midY, x2 - Scale(10), midY + Scale(20)));
					if(stMbRowDetail[r]) stMbRowDetail[r]->setRelativePosition(irr::core::recti(x2 - Scale(4), Scale(2), x3 - Scale(10), innerH - Scale(2)));
					if(stMbRowOrigin[r]) stMbRowOrigin[r]->setRelativePosition(irr::core::recti(x3 - Scale(4), midY, x4 - Scale(10), midY + Scale(20)));
					if(stMbRowDate[r]) stMbRowDate[r]->setRelativePosition(irr::core::recti(x4 - Scale(4), midY, x5 - Scale(10), midY + Scale(20)));

					irr::s32 actBtnH = Scale(26);
					irr::s32 actY = (innerH - actBtnH) / 2;
					irr::s32 halfAct = (actionsW - Scale(12)) / 2;
					if(btnMbRowClaim[r]) btnMbRowClaim[r]->setRelativePosition(irr::core::recti(x5 - Scale(4), actY, x5 - Scale(4) + halfAct, actY + actBtnH));
					if(btnMbRowDiscard[r]) btnMbRowDiscard[r]->setRelativePosition(irr::core::recti(x5 - Scale(4) + halfAct + Scale(6), actY, tw - Scale(14), actY + actBtnH));
					if(stMbRowProcessed[r]) stMbRowProcessed[r]->setRelativePosition(irr::core::recti(x5 - Scale(4), midY, tw - Scale(14), midY + Scale(20)));
				}
			}
		}

		irr::s32 py = botY - pageBarH;
		if(stMbInfo) stMbInfo->setRelativePosition(irr::core::recti(pad, py + Scale(6), pad + Scale(200), botY));
		if(btnMbPrev) btnMbPrev->setRelativePosition(irr::core::recti(W / 2 - Scale(170), py, W / 2 - Scale(60), botY));
		if(stMbPage) stMbPage->setRelativePosition(irr::core::recti(W / 2 - Scale(55), py, W / 2 + Scale(55), botY));
		if(btnMbNext) btnMbNext->setRelativePosition(irr::core::recti(W / 2 + Scale(60), py, W / 2 + Scale(170), botY));
	}

	if(wConfirmPurchase) {
		irr::s32 cw = std::min<irr::s32>(Scale(500), W - 2 * pad), ch = Scale(210);
		wConfirmPurchase->setRelativePosition(irr::core::recti((W - cw) / 2, (H - ch) / 2, (W + cw) / 2, (H + ch) / 2));
		if(stConfirmPurchaseTitle) stConfirmPurchaseTitle->setRelativePosition(irr::core::recti(Scale(18), Scale(12), cw - Scale(18), Scale(42)));
		if(stConfirmPurchaseMsg) stConfirmPurchaseMsg->setRelativePosition(irr::core::recti(Scale(18), Scale(48), cw - Scale(18), ch - Scale(58)));
		irr::s32 halfW = (cw - Scale(54)) / 2;
		if(btnConfirmYes) btnConfirmYes->setRelativePosition(irr::core::recti(Scale(18), ch - Scale(48), Scale(18) + halfW, ch - Scale(12)));
		if(btnConfirmNo) btnConfirmNo->setRelativePosition(irr::core::recti(Scale(36) + halfW, ch - Scale(48), cw - Scale(18), ch - Scale(12)));
	}
	// 6. Ranking Menu (2-column: PvP Season + Level Ranking)
	if(wRankingMenu) {
		wRankingMenu->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stRankingTitle, Scale(340), nullptr, nullptr);
		btnRankingBack->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(58);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 panelH = std::max<irr::s32>(Scale(280), botY - gridTop - pageBarH - Scale(10));
		const irr::s32 gap = Scale(16);
		const irr::s32 colW = (W - 2 * pad - gap) / 2;

		auto layoutRankCol = [&](irr::gui::IGUIStaticText* pnl, irr::s32 px,
			irr::gui::IGUIStaticText* ttl, irr::gui::IGUIStaticText* h0, irr::gui::IGUIStaticText* h1, irr::gui::IGUIStaticText* h2,
			irr::gui::IGUIStaticText* r0[10], irr::gui::IGUIStaticText* r1[10], irr::gui::IGUIStaticText* r2[10],
			irr::gui::IGUIButton* bPrev, irr::gui::IGUIStaticText* stPg, irr::gui::IGUIButton* bNext) {
			if(pnl) {
				pnl->setRelativePosition(irr::core::recti(px, gridTop, px + colW, gridTop + panelH));
				if(ttl) ttl->setRelativePosition(irr::core::recti(Scale(14), Scale(10), colW - Scale(14), Scale(32)));
				irr::s32 posW = Scale(46);
				irr::s32 valW = Scale(150);
				irr::s32 usrW = std::max<irr::s32>(Scale(100), colW - posW - valW - Scale(28));
				irr::s32 x0 = Scale(14), x1 = x0 + posW, x2 = x1 + usrW;
				irr::s32 thY = Scale(38), thH = Scale(22);
				if(h0) h0->setRelativePosition(irr::core::recti(x0, thY, x1 - 4, thY + thH));
				if(h1) h1->setRelativePosition(irr::core::recti(x1, thY, x2 - 4, thY + thH));
				if(h2) h2->setRelativePosition(irr::core::recti(x2, thY, colW - Scale(14), thY + thH));
				irr::s32 startY = thY + thH + Scale(6);
				irr::s32 rowH = std::max<irr::s32>(Scale(24), (panelH - startY - Scale(10)) / 10);
				for(int r = 0; r < 10; ++r) {
					irr::s32 ry = startY + r * rowH;
					if(r0[r]) r0[r]->setRelativePosition(irr::core::recti(x0, ry, x1 - 4, ry + rowH - 2));
					if(r1[r]) r1[r]->setRelativePosition(irr::core::recti(x1, ry, x2 - 4, ry + rowH - 2));
					if(r2[r]) r2[r]->setRelativePosition(irr::core::recti(x2, ry, colW - Scale(14), ry + rowH - 2));
				}
			}
			irr::s32 py = botY - pageBarH;
			irr::s32 cx = px + colW / 2;
			irr::s32 pgW = Scale(110), bw = Scale(96);
			if(stPg) stPg->setRelativePosition(irr::core::recti(cx - pgW / 2, py, cx + pgW / 2, botY));
			if(bPrev) bPrev->setRelativePosition(irr::core::recti(cx - pgW / 2 - bw - Scale(8), py, cx - pgW / 2 - Scale(8), botY));
			if(bNext) bNext->setRelativePosition(irr::core::recti(cx + pgW / 2 + Scale(8), py, cx + pgW / 2 + bw + Scale(8), botY));
		};

		layoutRankCol(pnlRankPvp, pad, stRankPvpTitle, thRankPvpPos, thRankPvpUser, thRankPvpRank,
			stRankPvpPos, stRankPvpUser, stRankPvpRank, btnRankPvpPrev, stRankPvpPage, btnRankPvpNext);
		layoutRankCol(pnlRankLvl, pad + colW + gap, stRankLvlTitle, thRankLvlPos, thRankLvlUser, thRankLvlLevel,
			stRankLvlPos, stRankLvlUser, stRankLvlLevel, btnRankLvlPrev, stRankLvlPage, btnRankLvlNext);
	}
	// 7. Replays Screen
	if(wReplay) {
		wReplay->setRelativePosition(irr::core::recti(0, 0, W, H));
		placeHeaderHelp(stReplayTitle, Scale(340), nullptr, nullptr);
		if(btnReplayCancel) btnReplayCancel->setRelativePosition(irr::core::recti(W - pad - Scale(165), topY + Scale(2), W - pad, topY + Scale(36)));

		const irr::s32 gridTop = topY + Scale(58);
		const irr::s32 pageBarH = Scale(34);
		const irr::s32 panelH = std::max<irr::s32>(Scale(280), botY - gridTop - pageBarH - Scale(10));
		const irr::s32 gap = Scale(16);
		const irr::s32 leftW = ((W - 2 * pad - gap) * 58) / 100;
		const irr::s32 rightW = (W - 2 * pad - gap) - leftW;

		if(pnlReplayLeft) {
			pnlReplayLeft->setRelativePosition(irr::core::recti(pad, gridTop, pad + leftW, gridTop + panelH));
			if(stReplayListTitle) stReplayListTitle->setRelativePosition(irr::core::recti(Scale(14), Scale(10), leftW - Scale(14), Scale(32)));
			irr::s32 numW = Scale(44);
			irr::s32 usableW = std::max<irr::s32>(Scale(240), leftW - numW - Scale(36));
			irr::s32 nameW = (usableW * 64) / 100;
			irr::s32 x0 = Scale(14), x1 = x0 + numW, x2 = x1 + nameW;
			irr::s32 thY = Scale(38), thH = Scale(22);
			if(thReplayNum) thReplayNum->setRelativePosition(irr::core::recti(x0, thY, x1 - 4, thY + thH));
			if(thReplayName) thReplayName->setRelativePosition(irr::core::recti(x1, thY, x2 - 12, thY + thH));
			if(thReplayDate) thReplayDate->setRelativePosition(irr::core::recti(x2, thY, leftW - Scale(14), thY + thH));
			if(thReplayAct) thReplayAct->setVisible(false);
			irr::s32 startY = thY + thH + Scale(6);
			irr::s32 rowH = std::max<irr::s32>(Scale(24), (panelH - startY - Scale(10)) / 10);
			for(int r = 0; r < 10; ++r) {
				irr::s32 ry = startY + r * rowH;
				if(stReplayRowNum[r]) stReplayRowNum[r]->setRelativePosition(irr::core::recti(x0, ry, x1 - 4, ry + rowH - 2));
				if(stReplayRowName[r]) stReplayRowName[r]->setRelativePosition(irr::core::recti(x1, ry, x2 - 12, ry + rowH - 2));
				if(stReplayRowDate[r]) stReplayRowDate[r]->setRelativePosition(irr::core::recti(x2, ry, leftW - Scale(14), ry + rowH - 2));
				if(btnReplayRowSelect[r]) btnReplayRowSelect[r]->setRelativePosition(irr::core::recti(x0, ry, leftW - Scale(14), ry + rowH - 2));
			}
		}
		{
			irr::s32 py = botY - pageBarH;
			irr::s32 cx = pad + leftW / 2;
			irr::s32 pgW = Scale(110), bw = Scale(96);
			if(stReplayPage) stReplayPage->setRelativePosition(irr::core::recti(cx - pgW / 2, py, cx + pgW / 2, botY));
			if(btnReplayPrev) btnReplayPrev->setRelativePosition(irr::core::recti(cx - pgW / 2 - bw - Scale(8), py, cx - pgW / 2 - Scale(8), botY));
			if(btnReplayNext) btnReplayNext->setRelativePosition(irr::core::recti(cx + pgW / 2 + Scale(8), py, cx + pgW / 2 + bw + Scale(8), botY));
		}
		if(pnlReplayRight) {
			pnlReplayRight->setRelativePosition(irr::core::recti(pad + leftW + gap, gridTop, W - pad, gridTop + panelH));
			if(stReplayInfoTitle) stReplayInfoTitle->setRelativePosition(irr::core::recti(Scale(16), Scale(10), rightW - Scale(16), Scale(34)));
			irr::s32 dy = Scale(48);
			irr::s32 dh = Scale(26);
			irr::s32 dstep = Scale(34);
			if(stRepDetFile) stRepDetFile->setRelativePosition(irr::core::recti(Scale(16), dy, rightW - Scale(16), dy + dh));
			if(stRepDetDate) stRepDetDate->setRelativePosition(irr::core::recti(Scale(16), dy + dstep, rightW - Scale(16), dy + dstep + dh));
			if(stRepDetPlayer) stRepDetPlayer->setRelativePosition(irr::core::recti(Scale(16), dy + 2 * dstep, rightW - Scale(16), dy + 2 * dstep + dh));
			if(stRepDetRival) stRepDetRival->setRelativePosition(irr::core::recti(Scale(16), dy + 3 * dstep, rightW - Scale(16), dy + 3 * dstep + dh));
			if(stRepDetTurns) stRepDetTurns->setRelativePosition(irr::core::recti(Scale(16), dy + 4 * dstep, rightW - Scale(16), dy + 4 * dstep + dh));
			if(stRepDetResult) stRepDetResult->setRelativePosition(irr::core::recti(Scale(16), dy + 5 * dstep, rightW - Scale(16), panelH - Scale(64)));

			const irr::s32 btnGap = Scale(10);
			const irr::s32 bw = (rightW - Scale(32) - 2 * btnGap) / 3;
			const irr::s32 by1 = panelH - Scale(52);
			const irr::s32 by2 = panelH - Scale(16);
			if(btnLoadReplay) btnLoadReplay->setRelativePosition(irr::core::recti(Scale(16), by1, Scale(16) + bw, by2));
			if(btnRenameReplay) btnRenameReplay->setRelativePosition(irr::core::recti(Scale(16) + bw + btnGap, by1, Scale(16) + 2 * bw + btnGap, by2));
			if(btnDeleteReplay) btnDeleteReplay->setRelativePosition(irr::core::recti(Scale(16) + 2 * (bw + btnGap), by1, rightW - Scale(16), by2));
		}
	}
	(void)btnH;
	ResizeDuelRewardScreen();
}

irr::video::ITexture* Game::LoadRewardBgTexture() {
	if(!driver) return nullptr;
	const std::string localRel = "textures/bg_reward.jpg";
	auto tex = driver->getTexture(localRel.c_str());
	if(tex) return tex;

	Utils::MakeDirectory(EPRO_TEXT("textures"));
	std::vector<std::string> hosts = { "https://anidimension.online", "http://66.92.168.136:8080" };
	auto curl = curl_easy_init();
	if(curl) {
		for(const auto& host : hosts) {
			std::string url = host + "/api/textures/bg_reward.jpg";
			std::string bytes;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			long code = 0;
			auto res = curl_easy_perform(curl);
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
			if(res == CURLE_OK && code == 200 && !bytes.empty()) {
				std::ofstream out(localRel, std::ios::binary);
				if(out) {
					out.write(bytes.data(), bytes.size());
					out.close();
					tex = driver->getTexture(localRel.c_str());
				}
				if(!tex && device && device->getFileSystem()) {
					auto* memFile = device->getFileSystem()->createMemoryReadFile(
						const_cast<char*>(bytes.data()), static_cast<irr::s32>(bytes.size()), localRel.c_str(), false);
					if(memFile) {
						tex = driver->getTexture(memFile);
						memFile->drop();
					}
				}
				if(tex) break;
			}
		}
		curl_easy_cleanup(curl);
	}
	return tex;
}

irr::video::ITexture* Game::LoadPuzzlePieceTexture(const std::string& carpeta, int pieceNum) {
	if(carpeta.empty() || pieceNum <= 0 || !driver) return nullptr;
	std::string filename = "pieza_" + std::to_string(pieceNum) + ".png";
	std::string localRel = "textures/puzzles/" + carpeta + "/" + filename;
	auto tex = driver->getTexture(localRel.c_str());
	if(tex) return tex;

	Utils::MakeDirectory(EPRO_TEXT("textures"));
	Utils::MakeDirectory(EPRO_TEXT("textures/puzzles"));
	Utils::MakeDirectory(Utils::ToPathString("textures/puzzles/" + carpeta));
	std::vector<std::string> hosts = { "https://anidimension.online", "http://66.92.168.136:8080" };
	auto curl = curl_easy_init();
	if(curl) {
		for(const auto& host : hosts) {
			std::string url = host + "/api/puzzles/" + carpeta + "/" + filename;
			std::string bytes;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			long code = 0;
			auto res = curl_easy_perform(curl);
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
			if(res == CURLE_OK && code == 200 && !bytes.empty()) {
				std::ofstream out(localRel, std::ios::binary);
				if(out) {
					out.write(bytes.data(), bytes.size());
					out.close();
					tex = driver->getTexture(localRel.c_str());
				}
				if(!tex && device && device->getFileSystem()) {
					auto* memFile = device->getFileSystem()->createMemoryReadFile(
						const_cast<char*>(bytes.data()), static_cast<irr::s32>(bytes.size()), localRel.c_str(), false);
					if(memFile) {
						tex = driver->getTexture(memFile);
						memFile->drop();
					}
				}
				if(tex) break;
			}
		}
		curl_easy_cleanup(curl);
	}
	return tex;
}

void Game::ResizeDuelRewardScreen() {
	if(!wDuelReward) return;
	const irr::s32 W = window_size.Width;
	const irr::s32 H = window_size.Height;
	irr::s32 rw = std::min((irr::s32)(W * 0.84f), Scale(820));
	irr::s32 rh = std::min((irr::s32)(H * 0.84f), Scale(510));
	irr::s32 rx = (W - rw) / 2;
	irr::s32 ry = (H - rh) / 2;
	wDuelReward->setRelativePosition(irr::core::recti(rx, ry, rx + rw, ry + rh));
	if(imgDuelRewardBg) imgDuelRewardBg->setRelativePosition(irr::core::recti(0, 0, rw, rh));
	if(stDuelRewardHeader) stDuelRewardHeader->setRelativePosition(irr::core::recti(Scale(10), Scale(10), rw - Scale(10), Scale(46)));

	irr::s32 rightW = std::max(Scale(195), (irr::s32)(rw * 0.28f));
	irr::s32 leftW = rw - rightW - Scale(34);
	irr::s32 lx = Scale(14);
	irr::s32 rcolX = lx + leftW + Scale(12);

	if(stDuelRewardTable) {
		irr::s32 tblH = Scale(179);
		stDuelRewardTable->setRelativePosition(irr::core::recti(lx, Scale(56), lx + leftW, Scale(56) + tblH));
		irr::s32 c1 = (irr::s32)(leftW * 0.42f);
		irr::s32 c2 = (irr::s32)(leftW * 0.71f);
		irr::s32 rowTop = Scale(24);
		if(stDuelRewardColConcept) stDuelRewardColConcept->setRelativePosition(irr::core::recti(Scale(8), rowTop, c1, tblH - Scale(4)));
		if(stDuelRewardColExp) stDuelRewardColExp->setRelativePosition(irr::core::recti(c1, rowTop, c2, tblH - Scale(4)));
		if(stDuelRewardColSS) stDuelRewardColSS->setRelativePosition(irr::core::recti(c2, rowTop, leftW - Scale(6), tblH - Scale(4)));
	}
	if(stDuelRewardTotal) stDuelRewardTotal->setRelativePosition(irr::core::recti(lx, Scale(242), lx + leftW, Scale(278)));

	irr::s32 evTop = Scale(286);
	irr::s32 evBottom = rh - Scale(64);
	irr::s32 ico = std::max(Scale(44), std::min(Scale(64), evBottom - evTop - Scale(34)));
	if(stDuelRewardEventBox) stDuelRewardEventBox->setRelativePosition(irr::core::recti(lx, evTop, lx + leftW, evBottom));
	if(imgDuelRewardEvent) {
		imgDuelRewardEvent->setRelativePosition(irr::core::recti(lx + Scale(10), evTop + Scale(26), lx + Scale(10) + ico, evTop + Scale(26) + ico));
	}
	if(stDuelRewardEventText) {
		irr::s32 txtX = (imgDuelRewardEvent && imgDuelRewardEvent->isVisible()) ? (lx + Scale(18) + ico) : (lx + Scale(10));
		stDuelRewardEventText->setRelativePosition(irr::core::recti(txtX, evTop + Scale(26), lx + leftW - Scale(8), evBottom - Scale(4)));
	}

	if(stDuelRewardLuck) stDuelRewardLuck->setRelativePosition(irr::core::recti(rcolX, Scale(56), rw - Scale(14), Scale(88)));
	irr::s32 cardAreaTop = Scale(96);
	irr::s32 cardAreaBot = rh - Scale(126);
	irr::s32 cardH = std::max(Scale(120), cardAreaBot - cardAreaTop);
	irr::s32 cardW = (irr::s32)(cardH * 0.686f);
	irr::s32 cardX = rcolX + ((rw - Scale(14) - rcolX) - cardW) / 2;
	if(imgDuelRewardCard) imgDuelRewardCard->setRelativePosition(irr::core::recti(cardX, cardAreaTop, cardX + cardW, cardAreaTop + cardH));
	{
		const irr::s32 navW = Scale(26), navH = Scale(40);
		const irr::s32 navY = cardAreaTop + (cardH - navH) / 2;
		if(btnDuelRewardCardPrev) btnDuelRewardCardPrev->setRelativePosition(irr::core::recti(rcolX + Scale(2), navY, rcolX + Scale(2) + navW, navY + navH));
		if(btnDuelRewardCardNext) btnDuelRewardCardNext->setRelativePosition(irr::core::recti(rw - Scale(16) - navW, navY, rw - Scale(16), navY + navH));
	}
	if(stDuelRewardCardInfo) stDuelRewardCardInfo->setRelativePosition(irr::core::recti(rcolX, cardAreaBot + Scale(6), rw - Scale(14), rh - Scale(64)));

	irr::s32 btnY = rh - Scale(52);
	if(isAdventureMode) {
		irr::s32 btnW = Scale(182);
		irr::s32 btnGap = Scale(16);
		irr::s32 btnStart = (rw - (btnW * 3 + btnGap * 2)) / 2;
		if(btnDuelRewardSaveReplay) btnDuelRewardSaveReplay->setRelativePosition(irr::core::recti(btnStart, btnY, btnStart + btnW, btnY + Scale(38)));
		if(btnDuelRewardRematch) btnDuelRewardRematch->setRelativePosition(irr::core::recti(btnStart + btnW + btnGap, btnY, btnStart + btnW * 2 + btnGap, btnY + Scale(38)));
		if(btnDuelRewardAccept) btnDuelRewardAccept->setRelativePosition(irr::core::recti(btnStart + (btnW + btnGap) * 2, btnY, btnStart + btnW * 3 + btnGap * 2, btnY + Scale(38)));
	} else {
		irr::s32 btnW = Scale(205);
		irr::s32 btnGap = Scale(24);
		irr::s32 btnStart = (rw - (btnW * 2 + btnGap)) / 2;
		if(btnDuelRewardSaveReplay) btnDuelRewardSaveReplay->setRelativePosition(irr::core::recti(btnStart, btnY, btnStart + btnW, btnY + Scale(38)));
		if(btnDuelRewardAccept) btnDuelRewardAccept->setRelativePosition(irr::core::recti(btnStart + btnW + btnGap, btnY, btnStart + btnW * 2 + btnGap, btnY + Scale(38)));
	}
}

void Game::SetDuelRewardCardIndex(int idx) {
	if(activeDuelRewardCardCodes.empty()) {
		if(btnDuelRewardCardPrev) btnDuelRewardCardPrev->setVisible(false);
		if(btnDuelRewardCardNext) btnDuelRewardCardNext->setVisible(false);
		return;
	}
	int n = (int)activeDuelRewardCardCodes.size();
	duelRewardCardIndex = ((idx % n) + n) % n;
	uint32_t code = activeDuelRewardCardCodes[duelRewardCardIndex];
	activeDuelRewardCardCode = code;
	if(imgDuelRewardCard) {
		auto cTex = code > 0 ? imageManager.GetTextureCard(code, ART, false, true) : imageManager.tCover[0];
		imgDuelRewardCard->setImage(cTex ? cTex : imageManager.tCover[0]);
		if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) activeDuelRewardCardCode = 0;
	}
	if(stDuelRewardCardInfo) {
		std::wstring prefix = (n > 1) ? epro::format(L"({}/{}) ", duelRewardCardIndex + 1, n) : L"";
		std::wstring cTxt = epro::format(L"{}[{}]\n{}", prefix, BufferIO::DecodeUTF8(activeDuelRewardCardRarezas[duelRewardCardIndex]), BufferIO::DecodeUTF8(activeDuelRewardCardNames[duelRewardCardIndex]));
		stDuelRewardCardInfo->setText(cTxt.c_str());
	}
	bool showNav = n > 1;
	if(btnDuelRewardCardPrev) { btnDuelRewardCardPrev->setVisible(showNav); if(wDuelReward) wDuelReward->bringToFront(btnDuelRewardCardPrev); }
	if(btnDuelRewardCardNext) { btnDuelRewardCardNext->setVisible(showNav); if(wDuelReward) wDuelReward->bringToFront(btnDuelRewardCardNext); }
}
void Game::ShowDuelRewardWindow() {
	if(!wDuelReward || !pendingDuelReward.valid) return;
	const auto& d = pendingDuelReward;
	ResizeDuelRewardScreen();

	if(imgDuelRewardBg) {
		auto bg = LoadRewardBgTexture();
		if(bg) imgDuelRewardBg->setImage(bg);
	}
	if(stDuelRewardHeader) {
		stDuelRewardHeader->setText(d.isWin ? L"\u00A1\u00A1 VICTORIA EN DUELO !!" : L"DERROTA EN DUELO");
		stDuelRewardHeader->setOverrideColor(d.isWin ? irr::video::SColor(255, 255, 215, 80) : irr::video::SColor(255, 252, 165, 165));
	}

	int avaExpBonus = (int)std::round(d.expBase * (d.avaExpPct / 100.0));
	int avaSSBonus = (int)std::round(d.ssBase * (d.avaSSPct / 100.0));
	int medExpBonus = (int)std::round(d.expBase * (d.medExpPct / 100.0));
	int medSSBonus = (int)std::round(d.ssBase * (d.medSSPct / 100.0));
	int clanExpBonus = (int)std::round(d.expBase * (d.clanExpPct / 100.0));
	int clanSSBonus = (int)std::round(d.ssBase * (d.clanSSPct / 100.0));
	int vipExpBonus = (int)std::round(d.expBase * (d.vipExpPct / 100.0));
	int vipSSBonus = (int)std::round(d.ssBase * (d.vipSSPct / 100.0));

	if(stDuelRewardTable) stDuelRewardTable->setText(L" \u25C6 RECOMPENSAS DE DUELO \u25C6");
	std::wstring cConcept = L"CONCEPTO\n\n\u2022 Base:\n\u2022 Avatar Activo:\n\u2022 Medallas & Logros:\n\u2022 Clan:\n\u2022 Membres\u00EDa VIP:";
	std::wstring cExp = epro::format(L"EXP.\n\n+{} EXP\n+{:.1f}% (+{} EXP)\n+{:.1f}% (+{} EXP)\n",
		d.expBase, d.avaExpPct, avaExpBonus, d.medExpPct, medExpBonus);
	std::wstring cSS = epro::format(L"STARSHIPS\n\n+{} SS\n+{:.1f}% (+{} SS)\n+{:.1f}% (+{} SS)\n",
		d.ssBase, d.avaSSPct, avaSSBonus, d.medSSPct, medSSBonus);
	if(d.clanExpPct > 0.0 || d.clanSSPct > 0.0 || !d.clanName.empty()) {
		cExp += epro::format(L"+{:.1f}% (+{} EXP)\n", d.clanExpPct, clanExpBonus);
		cSS += epro::format(L"+{:.1f}% (+{} SS)\n", d.clanSSPct, clanSSBonus);
	} else {
		cExp += L"Sin clan activo\n";
		cSS += L"Sin clan activo\n";
	}
	if(d.vipExpPct > 0.0 || d.vipSSPct > 0.0 || !d.vipName.empty()) {
		cExp += epro::format(L"+{:.1f}% (+{} EXP)", d.vipExpPct, vipExpBonus);
		cSS += epro::format(L"+{:.1f}% (+{} SS)", d.vipSSPct, vipSSBonus);
	} else {
		cExp += L"Sin VIP activo";
		cSS += L"Sin VIP activo";
	}
	if(d.ssFirstWin > 0) {
		cConcept += L"\n\u2022 Primera Victoria:";
		cExp += L"\n\u2014";
		cSS += epro::format(L"\n+{} SS", d.ssFirstWin);
	}
	if(stDuelRewardColConcept) stDuelRewardColConcept->setText(cConcept.c_str());
	if(stDuelRewardColExp) stDuelRewardColExp->setText(cExp.c_str());
	if(stDuelRewardColSS) stDuelRewardColSS->setText(cSS.c_str());

	std::wstring tot;
	if(!d.isWin) {
		tot = epro::format(L"TOTAL GANADO: +0 EXP  |  +0 STARSHIPS");
	} else if(d.expTotalGained < 0) {
		tot = epro::format(L"TOTAL: {} EXP (Ranked)  |  +{} STARSHIPS", d.expTotalGained, d.ssTotalGained);
	} else {
		tot = epro::format(L"TOTAL GANADO: +{} EXP  |  +{} STARSHIPS", d.expTotalGained, d.ssTotalGained);
	}
	if(d.leveledUp) tot += epro::format(L"  (\u00A1NIVEL {}!)", d.newLevel);
	if(stDuelRewardTotal) stDuelRewardTotal->setText(tot.c_str());

	if(stDuelRewardLuck) {
		stDuelRewardLuck->setText(epro::format(L"SUERTE TOTAL: +{:.1f}%", d.totalLuckPct).c_str());
	}

	activeDuelRewardCardCode = d.cardCode;
	if(imgDuelRewardCard) {
		auto cTex = d.cardCode > 0 ? imageManager.GetTextureCard(d.cardCode, ART, false, true) : imageManager.tCover[0];
		imgDuelRewardCard->setImage(cTex ? cTex : imageManager.tCover[0]);
		if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) activeDuelRewardCardCode = 0;
	}
	if(stDuelRewardCardInfo) {
		if(d.cardCode > 0 && !d.cardName.empty()) {
			std::wstring cTxt = epro::format(L"[{}]\n{}", BufferIO::DecodeUTF8(d.cardRareza), BufferIO::DecodeUTF8(d.cardName));
			for(const auto& line : d.extraCardsLines) {
				cTxt += L"\n+ VIP: " + BufferIO::DecodeUTF8(line);
			}
			stDuelRewardCardInfo->setText(cTxt.c_str());
		} else {
			stDuelRewardCardInfo->setText(L"Sin carta obtenida");
		}
	}

		activeDuelRewardCardCodes.clear();
	activeDuelRewardCardNames.clear();
	activeDuelRewardCardRarezas.clear();
	if(d.cardCode > 0 && !d.cardName.empty()) {
		activeDuelRewardCardCodes.push_back(d.cardCode);
		activeDuelRewardCardNames.push_back(d.cardName);
		activeDuelRewardCardRarezas.push_back(d.cardRareza);
	}
	for(size_t ei = 0; ei < d.extraCardCodes.size() && ei < d.extraCardNames.size(); ++ei) {
		activeDuelRewardCardCodes.push_back(d.extraCardCodes[ei]);
		activeDuelRewardCardNames.push_back(d.extraCardNames[ei]);
		activeDuelRewardCardRarezas.push_back(ei < d.extraCardRarezas.size() ? d.extraCardRarezas[ei] : "Comun");
	}
	if(!activeDuelRewardCardCodes.empty()) {
		SetDuelRewardCardIndex(0);
	} else {
		if(btnDuelRewardCardPrev) btnDuelRewardCardPrev->setVisible(false);
		if(btnDuelRewardCardNext) btnDuelRewardCardNext->setVisible(false);
	}
	if(imgDuelRewardEvent) imgDuelRewardEvent->setVisible(false);
	if(stDuelRewardEventBox) stDuelRewardEventBox->setText(L" \u25C6 RECOMPENSAS DE EVENTOS \u25C6");
	std::wstring evTxt;
	if(d.isWin && d.puzzleActive) {
		if(d.puzzleDropped && d.puzzlePiece > 0) {
			evTxt += epro::format(L"\u2605 \u00A1NUEVA PIEZA DE ROMPECABEZAS! \u2605\nDesbloqueaste la Pieza #{} de 20 ({})\n\u00A1Revisa tu \u00C1lbum de Rompecabezas en la Web!", d.puzzlePiece, BufferIO::DecodeUTF8(d.puzzleTitle));
			if(imgDuelRewardEvent) {
				auto pTex = LoadPuzzlePieceTexture(d.puzzleCarpeta, d.puzzlePiece);
				if(pTex) {
					imgDuelRewardEvent->setImage(pTex);
					imgDuelRewardEvent->setVisible(true);
				}
			}
		} else {
			evTxt += L"\u2022 Rompecabezas: No se obtuvo ficha en este duelo.";
		}
	} else {
		evTxt += L"\u2022 Sin eventos de rompecabezas activos.";
	}
	if(d.orbDropped && !d.orbAtributo.empty()) {
		evTxt += epro::format(L"\n\u2605 \u00A1ORBE DE ESENCIA OBTENIDO!: 1x Orbe de {} (Total: {})", BufferIO::DecodeUTF8(d.orbAtributo), d.orbCantidad);
	}
	if(d.pvpDelta != 0) {
		evTxt += epro::format(L"\n\u2605 Rank PvP: {}{} pts | Total: {} pts ({})", d.pvpDelta > 0 ? L"+" : L"", d.pvpDelta, d.pvpTotal, BufferIO::DecodeUTF8(d.pvpRango));
	}
	if(!d.medalTitle.empty()) {
		evTxt += epro::format(L"\n\u2605 \u00A1MEDALLA DESBLOQUEADA!: {} \u2605", BufferIO::DecodeUTF8(d.medalTitle));
	}
	if(!d.statusMsg.empty() && d.statusMsg != "OK") {
		evTxt += L"\n\u2022 " + BufferIO::DecodeUTF8(d.statusMsg);
	}
		for(size_t ei = 0; ei < d.extraCardsLines.size(); ++ei) {
		if(!evTxt.empty()) evTxt += L"\n";
		evTxt += epro::format(L"\u2605 [Pase Cazador] Carta Extra {}: {}", ei + 1, BufferIO::DecodeUTF8(d.extraCardsLines[ei]));
	}
	if(stDuelRewardEventText) stDuelRewardEventText->setText(evTxt.c_str());
	ResizeDuelRewardScreen();

	if(btnDuelRewardSaveReplay) {
		btnDuelRewardSaveReplay->setText(L"GUARDAR REPETICION");
		btnDuelRewardSaveReplay->setEnabled(true);
		btnDuelRewardSaveReplay->setImage(tFlatBtnDark);
		btnDuelRewardSaveReplay->setPressedImage(tFlatBtnDark);
		btnDuelRewardSaveReplay->setDrawBorder(false);
		btnDuelRewardSaveReplay->setUseAlphaChannel(true);
		btnDuelRewardSaveReplay->setOverrideColor(irr::video::SColor(255, 226, 232, 240));
	}
	if(btnDuelRewardRematch) {
		btnDuelRewardRematch->setImage(tFlatBtnDark);
		btnDuelRewardRematch->setPressedImage(tFlatBtnDark);
		btnDuelRewardRematch->setDrawBorder(false);
		btnDuelRewardRematch->setUseAlphaChannel(true);
		btnDuelRewardRematch->setOverrideColor(irr::video::SColor(255, 250, 204, 21));
		btnDuelRewardRematch->setEnabled(isAdventureMode);
		btnDuelRewardRematch->setVisible(isAdventureMode);
	}
	if(btnDuelRewardAccept) {
		btnDuelRewardAccept->setImage(tFlatBtnDark);
		btnDuelRewardAccept->setPressedImage(tFlatBtnDark);
		btnDuelRewardAccept->setDrawBorder(false);
		btnDuelRewardAccept->setUseAlphaChannel(true);
		btnDuelRewardAccept->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
	}

	if(wMessage && wMessage->isVisible())
		wMessage->setVisible(false);
	if(wFileSave && wFileSave->isVisible())
		wFileSave->setVisible(false);
	if(device) device->setEventReceiver(&menuHandler);
	wDuelReward->setVisible(true);
	env->getRootGUIElement()->bringToFront(wDuelReward);
	if(imgDuelRewardEvent && imgDuelRewardEvent->isVisible()) {
		wDuelReward->bringToFront(imgDuelRewardEvent);
	}
	if(btnDuelRewardSaveReplay) {
		btnDuelRewardSaveReplay->setVisible(true);
		wDuelReward->bringToFront(btnDuelRewardSaveReplay);
	}
	if(btnDuelRewardRematch && isAdventureMode) {
		wDuelReward->bringToFront(btnDuelRewardRematch);
	}
	if(btnDuelRewardAccept) {
		btnDuelRewardAccept->setVisible(true);
		wDuelReward->bringToFront(btnDuelRewardAccept);
		if(pendingDuelReward.hasTrivia && pendingDuelReward.triviaCards.size() == 4) {
			duelRewardUnlockTime = 0;
			btnDuelRewardAccept->setEnabled(false);
			btnDuelRewardAccept->setText(L"Responde la trivia...");
			if(btnDuelRewardRematch && isAdventureMode) {
				btnDuelRewardRematch->setEnabled(false);
				btnDuelRewardRematch->setText(L"Responde la trivia...");
			}
			OpenTriviaModal(pendingDuelReward.triviaToken, pendingDuelReward.triviaPregunta, pendingDuelReward.triviaCards,
				pendingDuelReward.triviaWaitSec, pendingDuelReward.triviaAnswerSec);
			pendingDuelReward.hasTrivia = false;
		} else {
			StartDuelRewardCountdown();
		}
	}
}

void Game::StartDuelRewardCountdown() {
	static thread_local std::mt19937 rewardRng(std::random_device{}() ^ static_cast<uint32_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
	std::uniform_int_distribution<uint32_t> rewardDist(6000u, 15000u);
	duelRewardUnlockTime = device ? (device->getTimer()->getTime() + rewardDist(rewardRng)) : 0;
	if(btnDuelRewardAccept) {
		btnDuelRewardAccept->setEnabled(duelRewardUnlockTime == 0);
		if(duelRewardUnlockTime == 0) btnDuelRewardAccept->setText(L"Aceptar");
	}
	if(btnDuelRewardRematch && isAdventureMode && btnDuelRewardRematch->isVisible()) {
		btnDuelRewardRematch->setEnabled(duelRewardUnlockTime == 0);
		if(duelRewardUnlockTime == 0) btnDuelRewardRematch->setText(L"Revancha");
	}
}

void Game::OpenTriviaModal(const std::string& token, const std::string& pregunta, const std::vector<uint32_t>& cards, int waitSec, int answerSec, const std::wstring& customSub) {
	if(!env || !device || cards.size() != 4) return;
	const int W = (int)window_size.Width;
	const int H = (int)window_size.Height;
	if(!wTriviaModal) {
		wTriviaModal = env->addStaticText(L"", irr::core::recti(0, 0, W, H), false, false, 0, -1, true);
		wTriviaModal->setBackgroundColor(irr::video::SColor(205, 4, 8, 18));
		wTriviaBox = env->addStaticText(L"", irr::core::recti(0, 0, 100, 100), false, false, wTriviaModal, -1, true);
		wTriviaBox->setBackgroundColor(irr::video::SColor(248, 11, 18, 34));
		stTriviaTitle = env->addStaticText(L"TRIVIA DEL DUELISTA", irr::core::recti(0, 0, 100, 30), false, false, wTriviaBox);
		stTriviaTitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stTriviaTitle->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		stTriviaSubtitle = env->addStaticText(L"", irr::core::recti(0, 0, 100, 26), false, true, wTriviaBox);
		stTriviaSubtitle->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stTriviaSubtitle->setOverrideColor(irr::video::SColor(255, 203, 213, 225));
		stTriviaQuestion = env->addStaticText(L"", irr::core::recti(0, 0, 100, 40), false, true, wTriviaBox);
		stTriviaQuestion->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stTriviaQuestion->setOverrideColor(irr::video::SColor(255, 56, 208, 255));
		stTriviaTimer = env->addStaticText(L"", irr::core::recti(0, 0, 100, 28), false, false, wTriviaBox);
		stTriviaTimer->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		stTriviaTimer->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
		for(int i = 0; i < 4; ++i) {
			btnTriviaCard[i] = irr::gui::CGUIImageButton::addImageButton(env, irr::core::recti(0, 0, 100, 145), wTriviaBox, BUTTON_TRIVIA_CARD_0 + i);
			btnTriviaCard[i]->setDrawBorder(false);
			btnTriviaCard[i]->setUseAlphaChannel(true);
		}
	}
	wTriviaModal->setRelativePosition(irr::core::recti(0, 0, W, H));
	const int boxW = std::min(W - Scale(30), Scale(760));
	const int boxH = std::min(H - Scale(30), Scale(430));
	const int boxX = (W - boxW) / 2;
	const int boxY = (H - boxH) / 2;
	wTriviaBox->setRelativePosition(irr::core::recti(boxX, boxY, boxX + boxW, boxY + boxH));

	stTriviaTitle->setRelativePosition(irr::core::recti(Scale(16), Scale(12), boxW - Scale(16), Scale(42)));
	if(loginTitleFont) stTriviaTitle->setOverrideFont(loginTitleFont);
	stTriviaSubtitle->setRelativePosition(irr::core::recti(Scale(16), Scale(44), boxW - Scale(16), Scale(70)));
	stTriviaSubtitle->setText(customSub.empty() ? L"\u00A1T\u00F3mate un descanso y responde esta trivia!" : customSub.c_str());
	stTriviaQuestion->setRelativePosition(irr::core::recti(Scale(20), Scale(74), boxW - Scale(20), Scale(116)));
	if(adventureSelectFont) stTriviaQuestion->setOverrideFont(adventureSelectFont);
	stTriviaQuestion->setText(L"Preparando las cartas...");

	const int cardGap = Scale(18);
	const int availW = boxW - Scale(48) - cardGap * 3;
	const int cardW = std::min(Scale(155), availW / 4);
	const int cardH = std::min(boxH - Scale(180), (int)(cardW * 1.45f));
	const int totalCardsW = cardW * 4 + cardGap * 3;
	const int startX = (boxW - totalCardsW) / 2;
	const int cardY = Scale(124);
	for(int i = 0; i < 4; ++i) {
		triviaCardCodes[i] = cards[i];
		const int cx = startX + i * (cardW + cardGap);
		btnTriviaCard[i]->setRelativePosition(irr::core::recti(cx, cardY, cx + cardW, cardY + cardH));
		btnTriviaCard[i]->setImageSize(irr::core::dimension2di(cardW, cardH));
		btnTriviaCard[i]->setImage(imageManager.tCover[0]);
		btnTriviaCard[i]->setEnabled(false);
		btnTriviaCard[i]->setVisible(true);
		// Pre-warm card textures while face down
		imageManager.GetTextureCard(cards[i], imgType::ART);
	}
	stTriviaTimer->setRelativePosition(irr::core::recti(Scale(16), cardY + cardH + Scale(14), boxW - Scale(16), boxH - Scale(10)));
	if(adventureSelectFont) stTriviaTimer->setOverrideFont(adventureSelectFont);

	triviaActiveToken = token;
	triviaActiveQuestion = pregunta;
	triviaRevealed = false;
	triviaSubmitting = false;
	triviaActive = true;
	const uint32_t nowMs = device->getTimer()->getTime();
	const uint32_t wSec = (uint32_t)std::max(3, waitSec);
	const uint32_t aSec = (uint32_t)std::max(8, answerSec);
	triviaRevealAtMs = nowMs + wSec * 1000u;
	triviaExpireAtMs = triviaRevealAtMs + aSec * 1000u;
	stTriviaTimer->setText(epro::format(L"Revelando cartas en {}s...", wSec).c_str());

	if(wDuelReward) wDuelReward->setVisible(false);
	wTriviaModal->setDrawBackground(true);
	wTriviaBox->setDrawBackground(true);
	wTriviaModal->setVisible(true);
	env->getRootGUIElement()->bringToFront(wTriviaModal);
}

void Game::SubmitTriviaAnswer(uint32_t passcode) {
	if(!triviaActive || triviaSubmitting) return;
	triviaSubmitting = true;
	for(int i = 0; i < 4; ++i) {
		if(btnTriviaCard[i]) btnTriviaCard[i]->setEnabled(false);
	}
	nlohmann::json body;
	body["token"] = triviaActiveToken;
	body["passcode"] = passcode;
	auto resp = CallSessionApi("/api/security/trivia-answer", sessionToken, body.dump());
	bool retry = resp.contains("retry") && resp["retry"].is_boolean() && resp["retry"].get<bool>();
	if(retry && resp.contains("trivia") && resp["trivia"].is_object()) {
		const auto& tc = resp["trivia"];
		std::string tTok = SafeJsonStr(tc, "token", "");
		std::string tPreg = SafeJsonStr(tc, "pregunta", "");
		std::vector<uint32_t> tCards;
		if(tc.contains("cards") && tc["cards"].is_array()) {
			for(const auto& c : tc["cards"]) tCards.push_back((uint32_t)(c.is_number() ? c.get<int>() : 0));
		}
		if(!tTok.empty() && !tPreg.empty() && tCards.size() == 4) {
			OpenTriviaModal(tTok, tPreg, tCards, SafeJsonInt(tc, "waitSec", 5), SafeJsonInt(tc, "answerSec", 10),
				L"\u00A1Casi! Intenta con esta segunda trivia:");
			return;
		}
	}
	triviaActive = false;
	triviaSubmitting = false;
	if(wTriviaModal) wTriviaModal->setVisible(false);
	if(wDuelReward) {
		wDuelReward->setVisible(true);
		env->getRootGUIElement()->bringToFront(wDuelReward);
	}
	StartDuelRewardCountdown();
}

void Game::OpenStoreMenu() {
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();

	auto resp = CallSessionApi("/api/store", sessionToken);
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		playerStarShips = SafeJsonInt64(resp, "starShips", playerStarShips);
		playerCristales = SafeJsonInt64(resp, "cristales", playerCristales);
		storeAvatars.clear();
		if(resp.contains("avatars") && resp["avatars"].is_array()) {
			for(const auto& a : resp["avatars"]) {
				StoreAvatarItem it;
				it.id = SafeJsonInt(a, "id", 0);
				it.codigo = SafeJsonStr(a, "codigo", "");
				it.nombre = BufferIO::DecodeUTF8(SafeJsonStr(a, "nombre", ""));
				it.archivo = SafeJsonStr(a, "archivo", "");
				it.starShipsPct = a.value("starShipsPct", 0.0);
				it.expPct = a.value("expPct", 0.0);
				it.luckPct = a.value("luckPct", 0.0);
				it.precio = SafeJsonInt64(a, "precio", 0);
				it.precioCD = SafeJsonInt64(a, "precioCD", 0);
				storeAvatars.push_back(it);
			}
		}
		storeBoosters.clear();
		if(resp.contains("potenciadores") && resp["potenciadores"].is_array()) {
			for(const auto& p : resp["potenciadores"]) {
				StoreBoosterItem it;
				it.id = SafeJsonInt(p, "id", 0);
				it.tipoStat = SafeJsonStr(p, "tipoStat", "");
				it.nombre = BufferIO::DecodeUTF8(SafeJsonStr(p, "nombre", ""));
				it.porcentaje = p.value("porcentaje", 0.0);
				it.precio = SafeJsonInt64(p, "precio", 0);
				it.precioCD = SafeJsonInt64(p, "precioCD", 0);
				storeBoosters.push_back(it);
			}
		}
		storeVips.clear();
		if(resp.contains("pasesVip") && resp["pasesVip"].is_array()) {
			for(const auto& v : resp["pasesVip"]) {
				StoreVipItem it;
				it.id = SafeJsonInt(v, "id", 0);
				it.codigo = SafeJsonStr(v, "codigo", "");
				it.nombre = BufferIO::DecodeUTF8(SafeJsonStr(v, "nombre", ""));
				it.descripcion = BufferIO::DecodeUTF8(SafeJsonStr(v, "descripcion", ""));
				it.imagen = SafeJsonStr(v, "imagen", "vip_bronce.png");
				it.dias = SafeJsonInt(v, "dias", 7);
				it.expPct = v.value("expPct", 0.0);
				it.starShipsPct = v.value("starShipsPct", 0.0);
				it.luckPct = v.value("luckPct", 0.0);
				it.precioCD = SafeJsonInt64(v, "precioCD", 0);
				storeVips.push_back(it);
			}
		}
		if(stStoreVipActive) {
			if(resp.contains("vipActivo") && resp["vipActivo"].is_object()) {
				const auto& va = resp["vipActivo"];
				stStoreVipActive->setText(epro::format(
					L"VIP Activo: {} (+{:.1f}% EXP, +{:.1f}% SS, +{:.1f}% Luck)",
					BufferIO::DecodeUTF8(SafeJsonStr(va, "nombre", "")),
					va.value("expPct", 0.0), va.value("starShipsPct", 0.0), va.value("luckPct", 0.0)
				).c_str());
			} else {
				stStoreVipActive->setText(L"Sin membres\u00EDa VIP activa actualmente.");
			}
		}
	}
	if(stStoreBalance) stStoreBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
	if(stStoreBalanceCD) stStoreBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
	storeHubPage = 0;
	RefreshStoreHubCards();
	wStoreMenu->setVisible(true);
}

void Game::RefreshStoreHubCards() {
	if(stStoreHubPage) stStoreHubPage->setText(epro::format(L"P\u00E1gina {} / 2", storeHubPage + 1).c_str());
	if(btnStoreHubPrev) btnStoreHubPrev->setEnabled(storeHubPage > 0);
	if(btnStoreHubNext) btnStoreHubNext->setEnabled(storeHubPage < 1);
	for(int si = 0; si < 6; ++si) {
		bool show = (storeHubPage == 0 && si < 5) || (storeHubPage == 1 && si == 5);
		if(wStoreHubCards[si]) wStoreHubCards[si]->setVisible(show);
		if(btnStoreHubActions[si]) btnStoreHubActions[si]->setVisible(show);
	}
	ResizeEconomyScreens();
}

static std::string ToLowerAscii(const std::wstring& w) {
	std::string s = BufferIO::EncodeUTF8(w);
	for(char& ch : s) ch = (char)tolower((unsigned char)ch);
	return s;
}

void Game::OpenStoreDonations() {
	HideAllEcosystemScreens();
	ResizeEconomyScreens();
	wStoreDonations->setVisible(true);
}

void Game::OpenStoreAvatars() {
	HideAllEcosystemScreens();
	storeAvaPage = 0;
	if(ebStoreAvaSearch) ebStoreAvaSearch->setText(L"");
	RefreshStoreAvatarsPage();
	ResizeEconomyScreens();
	wStoreAvatars->setVisible(true);
}

void Game::OpenAvatarPreview(int slotIdx) {
	int pos = storeAvaPage * 10 + slotIdx;
	if(pos < 0 || pos >= (int)storeAvaFiltered.size()) return;
	const auto& a = storeAvatars[storeAvaFiltered[pos]];
	if(imgAvatarPreview) imgAvatarPreview->setImage(LoadAvatarTexture(a.archivo));
	if(stAvatarPreviewName) stAvatarPreviewName->setText(a.nombre.c_str());
	if(stAvatarPreviewStats)
		stAvatarPreviewStats->setText(epro::format(L"EXP +{:.0f}%   \u2022   StarShips +{:.0f}%   \u2022   Luck +{:.0f}%", a.expPct, a.starShipsPct, a.luckPct).c_str());
	ResizeEconomyScreens();
	if(wAvatarPreviewOverlay) {
		wAvatarPreviewOverlay->setVisible(true);
		if(wStoreAvatars) wStoreAvatars->bringToFront(wAvatarPreviewOverlay);
	}
}

void Game::RefreshStoreAvatarsPage() {
	if(stStoreAvaBalance)
		stStoreAvaBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
	if(stStoreAvaBalanceCD)
		stStoreAvaBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
	std::string q = ebStoreAvaSearch ? ToLowerAscii(ebStoreAvaSearch->getText()) : "";
	storeAvaFiltered.clear();
	for(int i = 0; i < (int)storeAvatars.size(); ++i) {
		if(q.empty()) {
			storeAvaFiltered.push_back(i);
		} else {
			std::string nom = BufferIO::EncodeUTF8(storeAvatars[i].nombre);
			std::string cod = storeAvatars[i].codigo;
			for(char& ch : nom) ch = (char)tolower((unsigned char)ch);
			for(char& ch : cod) ch = (char)tolower((unsigned char)ch);
			if(nom.find(q) != std::string::npos || cod.find(q) != std::string::npos)
				storeAvaFiltered.push_back(i);
		}
	}
	int totalPages = std::max(1, ((int)storeAvaFiltered.size() + 9) / 10);
	if(storeAvaPage >= totalPages) storeAvaPage = totalPages - 1;
	if(storeAvaPage < 0) storeAvaPage = 0;
	for(int slot = 0; slot < 10; ++slot) {
		int pos = storeAvaPage * 10 + slot;
		if(pos < (int)storeAvaFiltered.size()) {
			const auto& a = storeAvatars[storeAvaFiltered[pos]];
			if(wAvaCards[slot]) wAvaCards[slot]->setVisible(true);
			if(imgAvaCardIcons[slot]) imgAvaCardIcons[slot]->setImage(LoadAvatarTexture(a.archivo));
			if(stAvaCardTitles[slot]) stAvaCardTitles[slot]->setText(a.nombre.c_str());
			if(stAvaCardStats[slot])
				stAvaCardStats[slot]->setText(epro::format(L"EXP +{:.0f}% | SS +{:.0f}% | Luck +{:.0f}%", a.expPct, a.starShipsPct, a.luckPct).c_str());
			if(btnAvaCardBuySS[slot]) {
				btnAvaCardBuySS[slot]->setVisible(a.precio > 0);
				btnAvaCardBuySS[slot]->setText(epro::format(L"{} SS", a.precio).c_str());
				btnAvaCardBuySS[slot]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
			}
			if(btnAvaCardBuyCD[slot]) {
				btnAvaCardBuyCD[slot]->setVisible(a.precioCD > 0);
				btnAvaCardBuyCD[slot]->setText(epro::format(L"{} CD", a.precioCD).c_str());
				btnAvaCardBuyCD[slot]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			}
		} else {
			if(wAvaCards[slot]) wAvaCards[slot]->setVisible(false);
		}
	}
	if(stStoreAvaPage) stStoreAvaPage->setText(epro::format(L"P\u00E1gina {} / {}", storeAvaPage + 1, totalPages).c_str());
	if(btnStoreAvaPrev) btnStoreAvaPrev->setEnabled(storeAvaPage > 0);
	if(btnStoreAvaNext) btnStoreAvaNext->setEnabled(storeAvaPage + 1 < totalPages);
	ResizeEconomyScreens();
}

void Game::OpenStoreBoosters() {
	HideAllEcosystemScreens();
	storeBstFilter = 0;
	storeBstPage = 0;
	RefreshStoreBoostersPage();
	ResizeEconomyScreens();
	wStoreBoosters->setVisible(true);
}

void Game::RefreshStoreBoostersPage() {
	if(stStoreBstBalance)
		stStoreBstBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
	if(stStoreBstBalanceCD)
		stStoreBstBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
	storeBstFiltered.clear();
	for(int i = 0; i < (int)storeBoosters.size(); ++i) {
		std::string ts = storeBoosters[i].tipoStat;
		for(char& ch : ts) ch = (char)tolower((unsigned char)ch);
		if(storeBstFilter == 0 ||
			(storeBstFilter == 1 && ts.find("exp") != std::string::npos) ||
			(storeBstFilter == 2 && (ts.find("star") != std::string::npos || ts.find("ss") != std::string::npos)) ||
			(storeBstFilter == 3 && ts.find("luck") != std::string::npos))
			storeBstFiltered.push_back(i);
	}
	int totalPages = std::max(1, ((int)storeBstFiltered.size() + 9) / 10);
	if(storeBstPage >= totalPages) storeBstPage = totalPages - 1;
	if(storeBstPage < 0) storeBstPage = 0;
	bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
	for(int slot = 0; slot < 10; ++slot) {
		int pos = storeBstPage * 10 + slot;
		if(pos < (int)storeBstFiltered.size()) {
			const auto& p = storeBoosters[storeBstFiltered[pos]];
			if(wBstCards[slot]) wBstCards[slot]->setVisible(true);
			std::string ts = p.tipoStat;
			for(char& ch : ts) ch = (char)tolower((unsigned char)ch);
			const char* icPath = ts.find("luck") != std::string::npos
				? "textures/boosters/luck.png"
				: (ts.find("star") != std::string::npos || ts.find("ss") != std::string::npos)
					? "textures/boosters/starships.png"
					: "textures/boosters/exp.png";
			if(imgBstCardIcons[slot]) {
				if(auto bt = driver->getTexture(icPath)) imgBstCardIcons[slot]->setImage(bt);
			}
			if(stBstCardTitles[slot]) stBstCardTitles[slot]->setText(p.nombre.c_str());
			if(stBstCardStats[slot]) {
				stBstCardStats[slot]->setText(epro::format(L"{} SS  |  {} CD", p.precio, p.precioCD).c_str());
				stBstCardStats[slot]->setVisible(false);
			}
			if(btnBstCardBuySS[slot]) {
				btnBstCardBuySS[slot]->setVisible(p.precio > 0);
				btnBstCardBuySS[slot]->setText(epro::format(L"{} SS", p.precio).c_str());
				btnBstCardBuySS[slot]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
			}
			if(btnBstCardBuyCD[slot]) {
				btnBstCardBuyCD[slot]->setVisible(p.precioCD > 0);
				btnBstCardBuyCD[slot]->setText(epro::format(L"{} CD", p.precioCD).c_str());
				btnBstCardBuyCD[slot]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			}
		} else {
			if(wBstCards[slot]) wBstCards[slot]->setVisible(false);
		}
	}
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	if(stStoreBstPage) stStoreBstPage->setText(epro::format(L"P\u00E1gina {} / {}", storeBstPage + 1, totalPages).c_str());
	if(btnStoreBstPrev) btnStoreBstPrev->setEnabled(storeBstPage > 0);
	if(btnStoreBstNext) btnStoreBstNext->setEnabled(storeBstPage + 1 < totalPages);
	ResizeEconomyScreens();
}

void Game::OpenStoreVip() {
	HideAllEcosystemScreens();
	if(stStoreVipBalance)
		stStoreVipBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
	if(stStoreVipBalanceCD)
		stStoreVipBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
	bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
	for(int i = 0; i < 6; ++i) {
		if(i < (int)storeVips.size()) {
			const auto& v = storeVips[i];
			if(wVipCards[i]) wVipCards[i]->setVisible(true);
			if(imgVipCardIcons[i]) {
				if(auto vt = driver->getTexture(("textures/vip/" + v.imagen).c_str()))
					imgVipCardIcons[i]->setImage(vt);
			}
			if(stVipCardTitles[i]) {
				std::wstring dispName = v.nombre;
				if(dispName.find(L"Cazador") != std::wstring::npos) {
					auto p = dispName.find(L"VIP ");
					if(p != std::wstring::npos) dispName.erase(p, 4);
				}
				stVipCardTitles[i]->setText(epro::format(L"{} ({} d\u00EDas)", dispName, v.dias).c_str());
			}
			if(stVipCardDescs[i]) stVipCardDescs[i]->setText(v.descripcion.c_str());
			if(stVipCardPrices[i]) {
				stVipCardPrices[i]->setText(epro::format(L"{} CD", v.precioCD).c_str());
				stVipCardPrices[i]->setVisible(false);
			}
			if(btnVipCardBuy[i]) {
				btnVipCardBuy[i]->setText(epro::format(L"Comprar ({} CD)", v.precioCD).c_str());
				btnVipCardBuy[i]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			}
		} else {
			if(wVipCards[i]) wVipCards[i]->setVisible(false);
		}
	}
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	ResizeEconomyScreens();
	wStoreVip->setVisible(true);
}

void Game::OpenStoreCards() {
	HideAllEcosystemScreens();
	auto resp = CallSessionApi("/api/store/cards", sessionToken);
	storeCards.clear();
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		playerStarShips = SafeJsonInt64(resp, "starShips", playerStarShips);
		playerCristales = SafeJsonInt64(resp, "cristales", playerCristales);
		if(resp.contains("cards") && resp["cards"].is_array()) {
			for(const auto& c : resp["cards"]) {
				StoreCardItem it;
				it.tiendaCartaId = SafeJsonInt(c, "tiendaCartaId", 0);
				it.passcode = (uint32_t)SafeJsonInt(c, "passcode", 0);
				it.nombre = BufferIO::DecodeUTF8(SafeJsonStr(c, "nombre", ""));
				it.rareza = BufferIO::DecodeUTF8(SafeJsonStr(c, "rareza", "Comun"));
				it.descripcionES = BufferIO::DecodeUTF8(SafeJsonStr(c, "descripcionES", ""));
				it.precio = SafeJsonInt64(c, "precio", 0);
				it.precioCD = SafeJsonInt64(c, "precioCD", 0);
				it.stockRestante = c.contains("stockRestante") && c["stockRestante"].is_number() ? c["stockRestante"].get<int>() : -1;
				it.yaComprada = c.value("yaComprada", false);
				storeCards.push_back(it);
			}
		}
	}
	storeCardFilter = 0;
	storeCardPage = 0;
	if(ebStoreCardSearch) ebStoreCardSearch->setText(L"");
	RefreshStoreCardsPage();
	ResizeEconomyScreens();
	wStoreCards->setVisible(true);
}

void Game::RefreshStoreCardsPage() {
	if(stStoreCardsBalance)
		stStoreCardsBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
	if(stStoreCardsBalanceCD)
		stStoreCardsBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
	std::string q = ebStoreCardSearch ? ToLowerAscii(ebStoreCardSearch->getText()) : "";
	storeCardFiltered.clear();
	for(int i = 0; i < (int)storeCards.size(); ++i) {
		const auto& c = storeCards[i];
		if(storeCardFilter == 1 && c.precio <= 0) continue;
		if(storeCardFilter == 2 && c.precioCD <= 0) continue;
		if(!q.empty()) {
			std::string nom = BufferIO::EncodeUTF8(c.nombre);
			for(char& ch : nom) ch = (char)tolower((unsigned char)ch);
			if(nom.find(q) == std::string::npos && std::to_string(c.passcode).find(q) == std::string::npos)
				continue;
		}
		storeCardFiltered.push_back(i);
	}
	int totalPages = std::max(1, ((int)storeCardFiltered.size() + 13) / 14);
	if(storeCardPage >= totalPages) storeCardPage = totalPages - 1;
	if(storeCardPage < 0) storeCardPage = 0;
	for(int slot = 0; slot < 14; ++slot) {
		storeCardPendingArt[slot] = 0;
		int pos = storeCardPage * 14 + slot;
		if(pos < (int)storeCardFiltered.size()) {
			const auto& c = storeCards[storeCardFiltered[pos]];
			if(wCardCards[slot]) wCardCards[slot]->setVisible(true);
			storeCardPendingArt[slot] = c.passcode;
			if(imgCardCardArts[slot]) {
				auto cTex = (c.passcode > 0) ? imageManager.GetTextureCard(c.passcode, ART, false, true) : nullptr;
				imgCardCardArts[slot]->setImage(cTex ? cTex : imageManager.tCover[0]);
			}
			if(stCardCardTitles[slot]) stCardCardTitles[slot]->setText(c.nombre.c_str());
			std::wstring stStr = c.yaComprada ? L"YA COMPRADA" : (c.stockRestante >= 0 ? epro::format(L"Stock: {}", c.stockRestante) : L"Disponible");
			if(stCardCardMeta[slot])
				stCardCardMeta[slot]->setText(epro::format(L"{} \u2022 {}", c.rareza, stStr).c_str());
			bool canBuy = !c.yaComprada && (c.stockRestante != 0);
			if(btnCardCardBuySS[slot]) {
				btnCardCardBuySS[slot]->setVisible(c.precio > 0);
				btnCardCardBuySS[slot]->setEnabled(canBuy);
				btnCardCardBuySS[slot]->setText(epro::format(L"{} SS", c.precio).c_str());
				btnCardCardBuySS[slot]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
			}
			if(btnCardCardBuyCD[slot]) {
				btnCardCardBuyCD[slot]->setVisible(c.precioCD > 0);
				btnCardCardBuyCD[slot]->setEnabled(canBuy);
				btnCardCardBuyCD[slot]->setText(epro::format(L"{} CD", c.precioCD).c_str());
				btnCardCardBuyCD[slot]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			}
		} else {
			if(wCardCards[slot]) wCardCards[slot]->setVisible(false);
		}
	}
	if(stStoreCardPage) stStoreCardPage->setText(epro::format(L"P\u00E1gina {} / {}", storeCardPage + 1, totalPages).c_str());
	if(btnStoreCardPrev) btnStoreCardPrev->setEnabled(storeCardPage > 0);
	if(btnStoreCardNext) btnStoreCardNext->setEnabled(storeCardPage + 1 < totalPages);
	ResizeEconomyScreens();
}

void Game::OpenStorePacks() {
	HideAllEcosystemScreens();
	auto resp = CallSessionApi("/api/store/packs", sessionToken);
	storePacks.clear();
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		playerStarShips = SafeJsonInt64(resp, "starShips", playerStarShips);
		bool isAdm = isPlayerAdmin || resp.value("isAdmin", false);
		if(resp.contains("packs") && resp["packs"].is_array()) {
			for(const auto& p : resp["packs"]) {
				bool act = p.value("activo", false);
				if(!isAdm && !act) continue;
				StorePackItem it;
				it.id = SafeJsonInt(p, "id", 0);
				std::string imgStr = SafeJsonStr(p, "imagenArchivo", "");
				auto picPos = imgStr.find("card-pic/");
				if(picPos != std::string::npos) {
					std::string numStr;
					for(size_t k = picPos + 9; k < imgStr.size() && isdigit((unsigned char)imgStr[k]); ++k)
						numStr.push_back(imgStr[k]);
					if(!numStr.empty()) it.coverPasscode = (uint32_t)strtoul(numStr.c_str(), nullptr, 10);
				}
				it.nombre = (act ? L"" : L"[Admin] ") + BufferIO::DecodeUTF8(SafeJsonStr(p, "nombre", ""));
				it.descripcion = BufferIO::DecodeUTF8(SafeJsonStr(p, "descripcion", ""));
				it.serieNombre = BufferIO::DecodeUTF8(SafeJsonStr(p, "serieNombre", ""));
				it.precio = SafeJsonInt64(p, "precioStarShips", 0);
				it.precioCD = SafeJsonInt64(p, "precioCD", 100);
				it.cartasPorSobre = SafeJsonInt(p, "cartasPorSobre", 3);
				it.totalCartasPool = SafeJsonInt(p, "totalCartasPool", 0);
				it.cartasObtenidas = SafeJsonInt(p, "cartasObtenidas", 0);
				storePacks.push_back(it);
			}
		}
	}
	storePackPage = 0;
	if(ebStorePackSearch) ebStorePackSearch->setText(L"");
	RefreshStorePacksPage();
	ResizeEconomyScreens();
	wStorePacks->setVisible(true);
}

void Game::RefreshStorePacksPage() {
	if(stStorePacksBalance)
		stStorePacksBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
	if(stStorePacksBalanceCD)
		stStorePacksBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
	std::string q = ebStorePackSearch ? ToLowerAscii(ebStorePackSearch->getText()) : "";
	storePackFiltered.clear();
	for(int i = 0; i < (int)storePacks.size(); ++i) {
		if(q.empty()) {
			storePackFiltered.push_back(i);
		} else {
			std::string nom = BufferIO::EncodeUTF8(storePacks[i].nombre);
			for(char& ch : nom) ch = (char)tolower((unsigned char)ch);
			if(nom.find(q) != std::string::npos)
				storePackFiltered.push_back(i);
		}
	}
	int totalPages = std::max(1, ((int)storePackFiltered.size() + 4) / 5);
	if(storePackPage >= totalPages) storePackPage = totalPages - 1;
	if(storePackPage < 0) storePackPage = 0;
	for(int slot = 0; slot < 12; ++slot) {
		storePackPendingArt[slot] = 0;
		if(slot >= 5) {
			if(wPackCards[slot]) wPackCards[slot]->setVisible(false);
			continue;
		}
		int pos = storePackPage * 5 + slot;
		if(pos < (int)storePackFiltered.size()) {
			const auto& p = storePacks[storePackFiltered[pos]];
			if(wPackCards[slot]) wPackCards[slot]->setVisible(true);
			storePackPendingArt[slot] = p.coverPasscode;
			if(imgPackCardArts[slot]) {
				auto pTex = (p.coverPasscode > 0) ? imageManager.GetTextureCard(p.coverPasscode, ART, false, true) : nullptr;
				imgPackCardArts[slot]->setImage(pTex ? pTex : imageManager.tCover[0]);
			}
			if(stPackCardTitles[slot]) stPackCardTitles[slot]->setText(p.nombre.c_str());
			if(stPackCardDescs[slot])
				stPackCardDescs[slot]->setText(epro::format(L"{} \u2022 {} cartas", p.serieNombre, p.totalCartasPool).c_str());
			if(stPackCardProgress[slot]) {
				int pct = (p.totalCartasPool > 0) ? ((p.cartasObtenidas * 100) / p.totalCartasPool) : 0;
				if(pct > 100) pct = 100;
				stPackCardProgress[slot]->setText(epro::format(L"Colecci\u00F3n: {}/{} ({}%)", p.cartasObtenidas, p.totalCartasPool, pct).c_str());
			}
			if(btnPackCardBuy[slot]) {
				btnPackCardBuy[slot]->setText(epro::format(L"{} SS", p.precio).c_str());
				btnPackCardBuy[slot]->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
			}
			if(btnPackCardBuyCD[slot]) {
				btnPackCardBuyCD[slot]->setText(epro::format(L"{} CD", p.precioCD).c_str());
				btnPackCardBuyCD[slot]->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
			}
		} else {
			if(wPackCards[slot]) wPackCards[slot]->setVisible(false);
		}
	}
	if(stStorePackPage) stStorePackPage->setText(epro::format(L"P\u00E1gina {} / {}", storePackPage + 1, totalPages).c_str());
	if(btnStorePackPrev) btnStorePackPrev->setEnabled(storePackPage > 0);
	if(btnStorePackNext) btnStorePackNext->setEnabled(storePackPage + 1 < totalPages);
	ResizeEconomyScreens();
}

void Game::RequestBuyAvatarIdx(int storeIdx, bool useCD) {
	if(storeIdx < 0 || storeIdx >= (int)storeAvatars.size()) return;
	const auto& a = storeAvatars[storeIdx];
	long long price = useCD ? a.precioCD : a.precio;
	long long bal = useCD ? playerCristales : playerStarShips;
	if(bal < price) {
		PopupMessage(epro::format(L"{} insuficientes. Necesitas {} y tienes {}.", useCD ? L"Cristales (CD)" : L"StarShips (SS)", price, bal));
		return;
	}
	pendingConfirmType = useCD ? 3 : 1;
	pendingConfirmId = a.id;
	pendingConfirmPrice = price;
	stConfirmPurchaseTitle->setText(L"CONFIRMAR COMPRA");
	stConfirmPurchaseMsg->setText(epro::format(L"\u00BFEst\u00E1s seguro de comprar \"{}\" por {} {}?\nAl confirmar se enviar\u00E1 a tu Buz\u00F3n.", a.nombre, price, useCD ? L"CD" : L"SS").c_str());
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::RequestBuyBoosterIdx(int storeIdx, bool useCD) {
	if(storeIdx < 0 || storeIdx >= (int)storeBoosters.size()) return;
	const auto& p = storeBoosters[storeIdx];
	long long price = useCD ? p.precioCD : p.precio;
	long long bal = useCD ? playerCristales : playerStarShips;
	if(bal < price) {
		PopupMessage(epro::format(L"{} insuficientes. Necesitas {} y tienes {}.", useCD ? L"Cristales (CD)" : L"StarShips (SS)", price, bal));
		return;
	}
	pendingConfirmType = useCD ? 4 : 2;
	pendingConfirmId = p.id;
	pendingConfirmPrice = price;
	stConfirmPurchaseTitle->setText(L"CONFIRMAR COMPRA");
	stConfirmPurchaseMsg->setText(epro::format(L"\u00BFEst\u00E1s seguro de comprar \"{}\" por {} {}?\nAl confirmar se enviar\u00E1 a tu Buz\u00F3n.", p.nombre, price, useCD ? L"CD" : L"SS").c_str());
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::RequestBuyVipIdx(int storeIdx) {
	if(storeIdx < 0 || storeIdx >= (int)storeVips.size()) return;
	const auto& v = storeVips[storeIdx];
	if(playerCristales < v.precioCD) {
		PopupMessage(epro::format(L"Cristales (CD) insuficientes. Necesitas {} CD y tienes {} CD.", v.precioCD, playerCristales));
		return;
	}
	pendingConfirmType = 5;
	pendingConfirmId = v.id;
	stConfirmPurchaseTitle->setText(L"CONFIRMAR PASE VIP");
	stConfirmPurchaseMsg->setText(epro::format(L"\u00BFEst\u00E1s seguro de comprar \"{} ({} d\u00EDas)\" por {} CD?\nAl confirmar se enviar\u00E1 a tu Buz\u00F3n.", v.nombre, v.dias, v.precioCD).c_str());
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::RequestBuyCardIdx(int storeIdx, bool useCD) {
	if(storeIdx < 0 || storeIdx >= (int)storeCards.size()) return;
	const auto& c = storeCards[storeIdx];
	long long price = useCD ? c.precioCD : c.precio;
	long long bal = useCD ? playerCristales : playerStarShips;
	if(bal < price) {
		PopupMessage(epro::format(L"{} insuficientes. Necesitas {} y tienes {}.", useCD ? L"Cristales (CD)" : L"StarShips (SS)", price, bal));
		return;
	}
	pendingConfirmType = useCD ? 7 : 6;
	pendingConfirmId = c.tiendaCartaId;
	stConfirmPurchaseTitle->setText(L"CONFIRMAR COMPRA DE CARTA");
	stConfirmPurchaseMsg->setText(epro::format(L"\u00BFEst\u00E1s seguro de comprar \"{}\" por {} {}?\nAl confirmar se enviar\u00E1 a tu Buz\u00F3n.", c.nombre, price, useCD ? L"CD" : L"SS").c_str());
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::RequestBuyPackIdx(int storeIdx, bool useCD) {
	if(storeIdx < 0 || storeIdx >= (int)storePacks.size()) return;
	const auto& p = storePacks[storeIdx];
	if(useCD) {
		if(playerCristales < p.precioCD) {
			PopupMessage(epro::format(L"Cristales insuficientes. Necesitas {} CD y tienes {} CD.", p.precioCD, playerCristales));
			return;
		}
	} else {
		if(playerStarShips < p.precio) {
			PopupMessage(epro::format(L"StarShips insuficientes. Necesitas {} SS y tienes {} SS.", p.precio, playerStarShips));
			return;
		}
	}
	pendingConfirmType = useCD ? 11 : 8;
	pendingConfirmId = p.id;
	stConfirmPurchaseTitle->setText(L"CONFIRMAR COMPRA DE SOBRE");
	if(useCD)
		stConfirmPurchaseMsg->setText(epro::format(L"\u00BFEst\u00E1s seguro de comprar y abrir \"{}\" por {} CD?\nLas {} cartas ir\u00E1n directo a tu inventario.", p.nombre, p.precioCD, p.cartasPorSobre).c_str());
	else
		stConfirmPurchaseMsg->setText(epro::format(L"\u00BFEst\u00E1s seguro de comprar y abrir \"{}\" por {} SS?\nLas {} cartas ir\u00E1n directo a tu inventario.", p.nombre, p.precio, p.cartasPorSobre).c_str());
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::ViewPackCardsIdx(int storeIdx) {
	if(storeIdx < 0 || storeIdx >= (int)storePacks.size()) return;
	const auto& p = storePacks[storeIdx];
	auto cResp = CallSessionApi(epro::format("/api/store/packs/{}/cards", p.id), sessionToken);
	packPoolCards.clear();
	if(cResp.contains("cards") && cResp["cards"].is_array()) {
		for(const auto& c : cResp["cards"]) {
			PackPoolCard pc;
			pc.passcode = (uint32_t)SafeJsonInt(c, "Passcode", 0);
			if(pc.passcode == 0) pc.passcode = (uint32_t)SafeJsonInt(c, "passcode", 0);
			pc.nombre = BufferIO::DecodeUTF8(SafeJsonStr(c, "Nombre", ""));
			if(pc.nombre.empty()) pc.nombre = BufferIO::DecodeUTF8(SafeJsonStr(c, "nombre", ""));
			pc.rareza = BufferIO::DecodeUTF8(SafeJsonStr(c, "Rareza", "Comun"));
			packPoolCards.push_back(pc);
		}
	}
	if(packPoolCards.empty()) {
		PopupMessage(p.nombre, L"Sin cartas registradas en este sobre.");
		return;
	}
	packPoolPage = 0;
	if(stPackPoolTitle) stPackPoolTitle->setText(epro::format(L"{} ({} cartas)", p.nombre, (int)packPoolCards.size()).c_str());
	RefreshPackPoolPage();
	ResizeEconomyScreens();
	if(wPackPoolOverlay) {
		wPackPoolOverlay->setVisible(true);
		if(wStorePacks) wStorePacks->bringToFront(wPackPoolOverlay);
	}
}

void Game::RefreshPackPoolPage() {
	int totalPages = std::max(1, ((int)packPoolCards.size() + 11) / 12);
	if(packPoolPage >= totalPages) packPoolPage = totalPages - 1;
	if(packPoolPage < 0) packPoolPage = 0;
	for(int slot = 0; slot < 12; ++slot) {
		packPoolPendingArt[slot] = 0;
		int pos = packPoolPage * 12 + slot;
		if(pos < (int)packPoolCards.size()) {
			const auto& c = packPoolCards[pos];
			if(wPackPoolCards[slot]) wPackPoolCards[slot]->setVisible(true);
			packPoolPendingArt[slot] = c.passcode;
			if(imgPackPoolArts[slot]) {
				auto plTex = (c.passcode > 0) ? imageManager.GetTextureCard(c.passcode, ART, false, true) : nullptr;
				imgPackPoolArts[slot]->setImage(plTex ? plTex : imageManager.tCover[0]);
			}
			if(stPackPoolNames[slot])
				stPackPoolNames[slot]->setText(epro::format(L"{}\n[{}]", c.nombre, c.rareza).c_str());
		} else {
			if(wPackPoolCards[slot]) wPackPoolCards[slot]->setVisible(false);
		}
	}
	if(stPackPoolPage) stPackPoolPage->setText(epro::format(L"P\u00E1gina {} / {}", packPoolPage + 1, totalPages).c_str());
	if(btnPackPoolPrev) btnPackPoolPrev->setEnabled(packPoolPage > 0);
	if(btnPackPoolNext) btnPackPoolNext->setEnabled(packPoolPage + 1 < totalPages);
}

void Game::ExecuteConfirmedPurchase() {
	if(wConfirmPurchase) wConfirmPurchase->setVisible(false);
	int cType = pendingConfirmType;
	int cId = pendingConfirmId;
	pendingConfirmType = 0;
	pendingConfirmId = 0;
	if(cType == 0) return;
	if(cType == -1) {
		if(btnConfirmYes) btnConfirmYes->setText(L"Confirmar");
		if(btnConfirmNo) btnConfirmNo->setVisible(true);
		return;
	}

	if(cType == 9) {
		nlohmann::json body;
		body["eventoId"] = cId;
		auto resp = CallSessionApi("/api/events/puzzles/exchange", sessionToken, body.dump());
		PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
		OpenEventsMenu(cId);
		return;
	}
	if(cType == 10) {
		auto resp = CallSessionApi("/api/clans/leave", sessionToken, "{}");
		PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
		OpenClansMenu();
		return;
	}

	nlohmann::json body;
	std::string ep;
	if(cType == 1 || cType == 3) {
		body["avatarId"] = cId;
		body["moneda"] = (cType == 3) ? "CD" : "SS";
		ep = "/api/store/buy-avatar";
	} else if(cType == 2 || cType == 4) {
		body["potenciadorId"] = cId;
		body["moneda"] = (cType == 4) ? "CD" : "SS";
		ep = "/api/store/buy-booster";
	} else if(cType == 5) {
		body["paseVipId"] = cId;
		ep = "/api/store/buy-vip";
	} else if(cType == 6 || cType == 7) {
		body["tiendaCartaId"] = cId;
		body["moneda"] = (cType == 7) ? "CD" : "SS";
		ep = "/api/store/buy-card";
	} else if(cType == 8 || cType == 11) {
		body["sobreId"] = cId;
		body["usarCD"] = (cType == 11);
		ep = "/api/store/packs/buy";
	} else return;

	auto resp = CallSessionApi(ep, sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		playerStarShips = SafeJsonInt64(resp, "starShipsTotales", playerStarShips);
		playerCristales = SafeJsonInt64(resp, "cristalesTotales", playerCristales);
		if(stStoreBalance) stStoreBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
		if(stStoreBalanceCD) stStoreBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
		if(stStoreAvaBalance) stStoreAvaBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
		if(stStoreAvaBalanceCD) stStoreAvaBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
		if(stStoreBstBalance) stStoreBstBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
		if(stStoreBstBalanceCD) stStoreBstBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
		if(stStoreVipBalance) stStoreVipBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
		if(stStoreVipBalanceCD) stStoreVipBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
		if(stStoreCardsBalance) stStoreCardsBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
		if(stStoreCardsBalanceCD) stStoreCardsBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
		if(stStorePacksBalance) stStorePacksBalance->setText(epro::format(L"StarShips: {} SS", playerStarShips).c_str());
		if(stStorePacksBalanceCD) stStorePacksBalanceCD->setText(epro::format(L"Cristales: {} CD", playerCristales).c_str());
		if(cType == 6 || cType == 7) OpenStoreCards();
		if(cType == 8) {
			FetchUserInventoryAndDecks();
			for(int i = 0; i < 3; ++i) {
				packRevealPendingArt[i] = 0;
				if(imgPackRevealArts[i]) imgPackRevealArts[i]->setVisible(false);
				if(stPackRevealNames[i]) stPackRevealNames[i]->setVisible(false);
			}
			if(stPackRevealTitle)
				stPackRevealTitle->setText(epro::format(L"\u00A1SOBRE ABIERTO! \u2014 {}", BufferIO::DecodeUTF8(SafeJsonStr(resp, "sobreNombre", "Sobre"))).c_str());
			if(resp.contains("cartas") && resp["cartas"].is_array()) {
				int idx = 0;
				for(const auto& pc : resp["cartas"]) {
					if(idx >= 3) break;
					uint32_t code = (uint32_t)SafeJsonInt(pc, "passcode", 0);
					packRevealPendingArt[idx] = code;
					if(imgPackRevealArts[idx]) {
						imgPackRevealArts[idx]->setImage(code > 0 ? imageManager.GetTextureCard(code, ART, false, true) : imageManager.tCover[0]);
						imgPackRevealArts[idx]->setVisible(true);
					}
					if(stPackRevealNames[idx]) {
						stPackRevealNames[idx]->setText(epro::format(L"{}\n[{}]",
							BufferIO::DecodeUTF8(SafeJsonStr(pc, "nombre", "")),
							BufferIO::DecodeUTF8(SafeJsonStr(pc, "rareza", ""))).c_str());
						stPackRevealNames[idx]->setVisible(true);
					}
					idx++;
				}
			}
			ResizeEconomyScreens();
			if(wPackRevealOverlay) {
				wPackRevealOverlay->setVisible(true);
				if(env && env->getRootGUIElement()) env->getRootGUIElement()->bringToFront(wPackRevealOverlay);
			}
			return;
		}
		PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, "mensaje", "Compra realizada y enviada a tu Buz\u00F3n.")));
	} else {
		PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo completar la compra.")));
	}
}

void Game::OpenPlayerProfile() {
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();

	auto resp = CallSessionApi("/api/profile", sessionToken);
	int pend = 0;
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		playerLevel = SafeJsonInt(resp, "nivel", playerLevel);
		playerStarShips = SafeJsonInt64(resp, "starShips", playerStarShips);
		playerCristales = SafeJsonInt64(resp, "cristales", playerCristales);
		pend = SafeJsonInt(resp, "buzonPendientes", 0);
	}
	if(btnProfileHubActions[2])
		btnProfileHubActions[2]->setText(pend > 0 ? epro::format(L"Abrir Buz\u00F3n ({})", pend).c_str() : L"Abrir Buz\u00F3n");
	ResizeEconomyScreens();
	wPlayerProfile->setVisible(true);
}

void Game::OpenProfileInfo() {
	HideAllEcosystemScreens();
	auto fullResp = CallSessionApi("/api/profile/full", sessionToken);
	auto profResp = CallSessionApi("/api/profile", sessionToken);
	long long cd = SafeJsonInt64(profResp, "cristales", playerCristales);
	playerCristales = cd;

	if(fullResp.contains("success") && fullResp["success"].is_boolean() && fullResp["success"].get<bool>() && fullResp.contains("user") && fullResp["user"].is_object()) {
		const auto& u = fullResp["user"];
		std::string av = SafeJsonStr(u, "AvaArchivo", "AVA-001.png");
		if(imgProfInfoAvatar) imgProfInfoAvatar->setImage(LoadAvatarTexture(av));
		int lvl = SafeJsonInt(u, "Nivel", 1);
		long long expIn = SafeJsonInt64(u, "ExpEnNivel", 0);
		long long expUp = SafeJsonInt64(u, "ExpParaSubir", 100);
		long long expTot = SafeJsonInt64(u, "Exp", 0);
		double pctLvl = u.value("PorcentajeNivel", 0.0);
		profLvlPct = pctLvl;
		long long ss = SafeJsonInt64(u, "StarShips", 0);
		int cond = SafeJsonInt(u, "PuntosConducta", 100);
		int decks = SafeJsonInt(u, "TotalDecks", 0);
		int avas = SafeJsonInt(u, "TotalAvatares", 0);
		int cUniq = SafeJsonInt(u, "CartasUnicasUsuario", 0);
		int cTot = SafeJsonInt(u, "TotalCartasServidor", 0);
		long long cCopias = SafeJsonInt64(u, "TotalCopiasUsuario", 0);
		double cPct = u.value("PorcentajeCartas", 0.0);
		profCardsPct = cPct;

		std::wstring fCreacion = BufferIO::DecodeUTF8(SafeJsonStr(u, "FechaCreacion", "-"));
		if(fCreacion.size() >= 10) fCreacion = fCreacion.substr(0, 10);

		if(stProfInfoLeftText) {
			stProfInfoLeftText->setText(epro::format(
				L"Usuario: {} ({})  [{}]\nNombre: {}\nPa\u00EDs: {}\nCorreo: {}\nRegistro: {}\nStarShips: {} SS  |  Cristales: {} CD\nConducta: {} / 100  |  Decks: {}  |  Avatares: {}",
				BufferIO::DecodeUTF8(SafeJsonStr(u, "Usuario", "")),
				BufferIO::DecodeUTF8(SafeJsonStr(u, "RolNombre", "Jugador")),
				BufferIO::DecodeUTF8(SafeJsonStr(u, "EstadoCuenta", "ACTIVO")),
				BufferIO::DecodeUTF8(SafeJsonStr(u, "Nombre", "-")),
				BufferIO::DecodeUTF8(SafeJsonStr(u, "PaisNombre", "Global")),
				BufferIO::DecodeUTF8(SafeJsonStr(u, "Correo", "-")),
				fCreacion, ss, cd, cond, decks, avas
			).c_str());
		}
		if(stProfLvlText) {
			stProfLvlText->setText(epro::format(
				L"Nivel de Duelista: Nv. {} / 300 ({:.1f}%)\nEXP: {} / {}  \u2022  Acumulada: {} EXP",
				lvl, pctLvl, expIn, expUp, expTot
			).c_str());
		}
		if(stProfCardsText) {
			stProfCardsText->setText(epro::format(
				L"Colecci\u00F3n de Cartas: {} / {} ({:.1f}%)\nTotal de copias en inventario: {} cartas",
				cUniq, cTot, cPct, cCopias
			).c_str());
		}

		if(stProfBonusVals[0]) stProfBonusVals[0]->setText(epro::format(L"Bono Total EXP\n+{:.2f}%", u.value("TotalBonusExp", 0.0)).c_str());
		if(stProfBonusVals[1]) stProfBonusVals[1]->setText(epro::format(L"Bono Total StarShips\n+{:.2f}%", u.value("TotalBonusStarShips", 0.0)).c_str());
		if(stProfBonusVals[2]) stProfBonusVals[2]->setText(epro::format(L"Bono Total Luck\n+{:.2f}%", u.value("TotalBonusLuck", 0.0)).c_str());

		if(stProfAvaTitle) {
			stProfAvaTitle->setText(epro::format(L"DESGLOSE: AVATAR ACTIVO ({} - {})",
				BufferIO::DecodeUTF8(SafeJsonStr(u, "AvaNombre", "")),
				BufferIO::DecodeUTF8(SafeJsonStr(u, "AvaCodigo", ""))).c_str());
		}
		if(stProfAvaBody) {
			stProfAvaBody->setText(epro::format(
				L"EXP (Base + Pot.): {:.1f}% + {:.1f}% = {:.1f}% / 300%\n"
				L"StarShips (Base + Pot.): {:.1f}% + {:.1f}% = {:.1f}% / 300%\n"
				L"Luck (Base + Pot.): {:.1f}% + {:.1f}% = {:.1f}% / 100%",
				u.value("AvaBaseExp", 0.0), u.value("AvaPotExp", 0.0), u.value("AvaTotalExp", 0.0),
				u.value("AvaBaseSS", 0.0), u.value("AvaPotSS", 0.0), u.value("AvaTotalSS", 0.0),
				u.value("AvaBaseLuck", 0.0), u.value("AvaPotLuck", 0.0), u.value("AvaTotalLuck", 0.0)
			).c_str());
		}

		if(stProfMedTitle) {
			stProfMedTitle->setText(epro::format(L"MEDALLAS ({} / {})",
				SafeJsonInt(u, "MedallasObtenidas", 0), SafeJsonInt(u, "MedallasTotales", 81)).c_str());
		}
		if(stProfMedBody) {
			stProfMedBody->setText(epro::format(
				L"EXP: +{:.2f}%\nStarShips: +{:.2f}%\nLuck: +{:.2f}%",
				u.value("MedExp", 0.0), u.value("MedSS", 0.0), u.value("MedLuck", 0.0)
			).c_str());
		}

		std::wstring clanTxt = SafeJsonInt(u, "ClanId", 0) > 0
			? epro::format(L"{} \u2022 Nv.{}", BufferIO::DecodeUTF8(SafeJsonStr(u, "ClanNombre", "")), SafeJsonInt(u, "ClanNivel", 1))
			: L"Sin Clan";
		if(stProfClanTitle) stProfClanTitle->setText(epro::format(L"CLAN ({})", clanTxt).c_str());
		if(stProfClanBody) {
			stProfClanBody->setText(epro::format(
				L"EXP: +{:.2f}%\nStarShips: +{:.2f}%\nLuck: +{:.2f}%",
				u.value("ClanExp", 0.0), u.value("ClanSS", 0.0), u.value("ClanLuck", 0.0)
			).c_str());
		}

		bool vipAct = u.value("VipActivo", false);
		std::wstring vipTxt = vipAct ? BufferIO::DecodeUTF8(SafeJsonStr(u, "VipNombre", "Activo")) : L"Sin VIP activo";
		if(stProfVipTitle) stProfVipTitle->setText(epro::format(L"VIP ({})", vipTxt).c_str());
		long long sec = SafeJsonInt64(u, "VipSegundosRestantes", 0);
		std::wstring remStr = L"Sin VIP activo";
		if(vipAct && sec > 0) {
			long long d = sec / 86400;
			long long h = (sec % 86400) / 3600;
			long long m = (sec % 3600) / 60;
			if(d > 0) remStr = epro::format(L"{} d\u00EDa(s), {} h", d, h);
			else if(h > 0) remStr = epro::format(L"{} h, {} min", h, m);
			else remStr = epro::format(L"{} min", std::max<long long>(1, m));
		}
		if(stProfVipBody) {
			stProfVipBody->setText(epro::format(
				L"EXP: +{:.2f}%  |  SS: +{:.2f}%  |  Luck: +{:.2f}%\nRestante: {}\nPase Cazador: {}",
				u.value("VipExp", 0.0), u.value("VipSS", 0.0), u.value("VipLuck", 0.0), remStr, (u.value("cazadorActivo", false) ? epro::format(L"Activo ({} - {})", BufferIO::DecodeUTF8(SafeJsonStr(u, "cazadorInicio", "")), BufferIO::DecodeUTF8(SafeJsonStr(u, "cazadorFin", ""))) : std::wstring(L"Inactivo"))
			).c_str());
		}

		if(stProfDuelsBody) {
			stProfDuelsBody->setText(epro::format(
				L"General: {} duelos ({:.1f}% WR) [{}V / {}D]\n"
				L"PvP: {} duelos ({:.1f}% WR) [{}V / {}D]\n"
				L"Aventura: {} duelos ({:.1f}% WR) [{}V / {}D]",
				SafeJsonInt(u, "DuelosTotales", 0), u.value("WinrateTotal", 0.0), SafeJsonInt(u, "VictoriasTotales", 0), SafeJsonInt(u, "DerrotasTotales", 0),
				SafeJsonInt(u, "DuelosPvp", 0), u.value("WinratePvp", 0.0), SafeJsonInt(u, "VictoriasPvp", 0), SafeJsonInt(u, "DerrotasPvp", 0),
				SafeJsonInt(u, "DuelosNpc", 0), u.value("WinrateNpc", 0.0), SafeJsonInt(u, "VictoriasNpc", 0), SafeJsonInt(u, "DerrotasNpc", 0)
			).c_str());
		}
	}
	ResizeEconomyScreens();
	wProfileInfo->setVisible(true);
}

irr::video::ITexture* Game::LoadMedalTexture(const std::string& filename) {
	if(filename.empty() || !driver) return nullptr;
	std::string localRel = "textures/medals/" + filename;
	bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS);
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false);
	auto tex = driver->getTexture(localRel.c_str());
	driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
	if(tex) return tex;

	Utils::MakeDirectory(EPRO_TEXT("textures"));
	Utils::MakeDirectory(EPRO_TEXT("textures/medals"));
	std::vector<std::string> hosts = { "https://anidimension.online", "http://66.92.168.136:8080" };
	auto curl = curl_easy_init();
	if(curl) {
		for(const auto& host : hosts) {
			std::string url = host + "/api/medals/img/" + filename;
			std::string bytes;
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
			curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
			curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
			curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
			long code = 0;
			auto res = curl_easy_perform(curl);
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
			if(res == CURLE_OK && code == 200 && !bytes.empty()) {
				std::ofstream out(localRel, std::ios::binary);
				if(out) { out.write(bytes.data(), bytes.size()); out.close(); }
				tex = driver->getTexture(localRel.c_str());
				if(tex) break;
			}
		}
		curl_easy_cleanup(curl);
	}
	return tex;
}

void Game::OpenProfileMedals() {
	HideAllEcosystemScreens();
	auto resp = CallSessionApi("/api/medallas", sessionToken);
	profileMedals.clear();
	if(resp.contains("medallas") && resp["medallas"].is_array()) {
		for(const auto& m : resp["medallas"]) {
			UserMedalItem it;
			it.id = SafeJsonInt(m, "Id", 0);
			it.titulo = BufferIO::DecodeUTF8(SafeJsonStr(m, "Titulo", ""));
			it.npcNombre = BufferIO::DecodeUTF8(SafeJsonStr(m, "NpcNombre", ""));
			it.archivo = SafeJsonStr(m, "Archivo", "");
			it.expPct = m.value("PorcentajeExp", 0.0);
			it.ssPct = m.value("PorcentajeStarShips", 0.0);
			it.luckPct = m.value("PorcentajeSuerte", 0.0);
			it.obtenida = m.value("Obtenida", false);
			it.esDestacada = m.value("EsDestacada", false);
			profileMedals.push_back(it);
		}
	}
	medalsPage = 0;
	RefreshProfileMedalsPage();
	ResizeEconomyScreens();
	wProfileMedals->setVisible(true);
}

void Game::RefreshProfileMedalsPage() {
	int totalPages = std::max(1, ((int)profileMedals.size() + 9) / 10);
	if(medalsPage >= totalPages) medalsPage = totalPages - 1;
	if(medalsPage < 0) medalsPage = 0;
	for(int slot = 0; slot < 10; ++slot) {
		int pos = medalsPage * 10 + slot;
		if(pos < (int)profileMedals.size()) {
			const auto& m = profileMedals[pos];
			if(wMedalCards[slot]) wMedalCards[slot]->setVisible(true);
			if(imgMedalIcons[slot]) {
				imgMedalIcons[slot]->setImage(LoadMedalTexture(m.archivo));
				imgMedalIcons[slot]->setColor(m.obtenida ? irr::video::SColor(255, 255, 255, 255) : irr::video::SColor(255, 65, 70, 85));
				imgMedalIcons[slot]->setVisible(true);
			}
			if(stMedalTitles[slot]) {
				std::wstring title = m.esDestacada ? (L"[DESTACADA] " + m.titulo) : m.titulo;
				stMedalTitles[slot]->setText(title.c_str());
				stMedalTitles[slot]->setOverrideColor(
					m.esDestacada ? irr::video::SColor(255, 52, 211, 153)
					: (m.obtenida ? irr::video::SColor(255, 248, 250, 252) : irr::video::SColor(255, 100, 116, 139)));
			}
			if(stMedalStats[slot]) {
				stMedalStats[slot]->setText(epro::format(
					L"EXP +{:.2f}%  \u2022  SS +{:.2f}%  \u2022  Luck +{:.2f}%",
					m.expPct, m.ssPct, m.luckPct
				).c_str());
				stMedalStats[slot]->setOverrideColor(m.obtenida ? irr::video::SColor(255, 147, 197, 253) : irr::video::SColor(255, 90, 102, 122));
			}
			if(stMedalOrigin[slot]) {
				stMedalOrigin[slot]->setText(m.npcNombre.empty() ? L"Modo Leyenda" : m.npcNombre.c_str());
				stMedalOrigin[slot]->setOverrideColor(m.obtenida ? irr::video::SColor(255, 148, 163, 184) : irr::video::SColor(255, 80, 92, 110));
			}
			if(stMedalActiveBadge[slot]) {
				if(m.esDestacada) {
					stMedalActiveBadge[slot]->setText(L"[DESTACADA]");
					stMedalActiveBadge[slot]->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
					stMedalActiveBadge[slot]->setBackgroundColor(irr::video::SColor(60, 52, 211, 153));
					stMedalActiveBadge[slot]->setVisible(true);
				} else if(!m.obtenida) {
					stMedalActiveBadge[slot]->setText(L"[BLOQUEADA]");
					stMedalActiveBadge[slot]->setOverrideColor(irr::video::SColor(255, 100, 116, 139));
					stMedalActiveBadge[slot]->setBackgroundColor(irr::video::SColor(60, 51, 65, 85));
					stMedalActiveBadge[slot]->setVisible(true);
				} else {
					stMedalActiveBadge[slot]->setVisible(false);
				}
			}
			if(btnMedalHighlight[slot]) {
				btnMedalHighlight[slot]->setVisible(m.obtenida && !m.esDestacada);
			}
		} else {
			if(wMedalCards[slot]) wMedalCards[slot]->setVisible(false);
		}
	}
	if(stMedalsPage) {
		stMedalsPage->setText(epro::format(L"P\u00E1gina {} / {}  ({} medallas)", medalsPage + 1, totalPages, (int)profileMedals.size()).c_str());
	}
	if(btnMedalsPrev) btnMedalsPrev->setEnabled(medalsPage > 0);
	if(btnMedalsNext) btnMedalsNext->setEnabled(medalsPage + 1 < totalPages);
	ResizeEconomyScreens();
}

void Game::HighlightMedalIdx(int slotIdx) {
	int pos = medalsPage * 10 + slotIdx;
	if(pos < 0 || pos >= (int)profileMedals.size()) return;
	if(!profileMedals[pos].obtenida || profileMedals[pos].esDestacada) return;
	nlohmann::json body;
	body["medallaId"] = profileMedals[pos].id;
	auto resp = CallSessionApi("/api/profile/medal/highlight", sessionToken, body.dump());
	if(resp.value("success", false)) {
		for(auto& m : profileMedals) m.esDestacada = (m.id == profileMedals[pos].id);
		RefreshProfileMedalsPage();
	} else {
		PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo destacar la medalla.")));
	}
}

void Game::SelectProfileMedal(int idx) { (void)idx; }

void Game::HighlightSelectedMedal() {
	HighlightMedalIdx(0);
}

void Game::OpenProfileAvatars() {
	HideAllEcosystemScreens();
	auto resp = CallSessionApi("/api/profile", sessionToken);
	profileAvatars.clear();
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		if(resp.contains("avatars") && resp["avatars"].is_array()) {
			for(const auto& a : resp["avatars"]) {
				UserAvatarItem it;
				it.usuarioAvatarId = SafeJsonInt(a, "usuarioAvatarId", 0);
				it.avatarId = SafeJsonInt(a, "avatarId", 0);
				it.codigo = SafeJsonStr(a, "codigo", "");
				it.nombre = BufferIO::DecodeUTF8(SafeJsonStr(a, "nombre", ""));
				it.archivo = SafeJsonStr(a, "archivo", "");
				it.baseExp = a.value("baseExp", 0.0);
				it.baseSS = a.value("baseStarShips", 0.0);
				it.baseLuck = a.value("baseLuck", 0.0);
				it.bonusExp = a.value("bonusExp", 0.0);
				it.bonusSS = a.value("bonusStarShips", 0.0);
				it.bonusLuck = a.value("bonusLuck", 0.0);
				it.totalExp = a.value("totalExp", 0.0);
				it.totalSS = a.value("totalStarShips", 0.0);
				it.totalLuck = a.value("totalLuck", 0.0);
				it.esActivo = a.value("esActivo", false);
				it.origen = BufferIO::DecodeUTF8(SafeJsonStr(a, "origen", ""));
				profileAvatars.push_back(it);
			}
		}
	}
	myAvaPage = 0;
	RefreshProfileAvatarsPage();
	ResizeEconomyScreens();
	wProfileAvatars->setVisible(true);
}

void Game::RefreshProfileAvatarsPage() {
	int totalPages = std::max(1, ((int)profileAvatars.size() + 9) / 10);
	if(myAvaPage >= totalPages) myAvaPage = totalPages - 1;
	if(myAvaPage < 0) myAvaPage = 0;
	for(int slot = 0; slot < 10; ++slot) {
		int pos = myAvaPage * 10 + slot;
		if(pos < (int)profileAvatars.size()) {
			const auto& a = profileAvatars[pos];
			if(wMyAvaCards[slot]) wMyAvaCards[slot]->setVisible(true);
			if(imgMyAvaIcons[slot]) {
				imgMyAvaIcons[slot]->setImage(LoadAvatarTexture(a.archivo));
				imgMyAvaIcons[slot]->setVisible(true);
			}
			if(stMyAvaTitles[slot]) {
				std::wstring title = a.esActivo ? (L"[ACTIVO] " + a.nombre + L" (#" + std::to_wstring(a.usuarioAvatarId) + L")")
				                                : (a.nombre + L" (#" + std::to_wstring(a.usuarioAvatarId) + L")");
				stMyAvaTitles[slot]->setText(title.c_str());
				stMyAvaTitles[slot]->setOverrideColor(a.esActivo ? irr::video::SColor(255, 52, 211, 153) : irr::video::SColor(255, 248, 250, 252));
			}
			if(stMyAvaStats[slot]) {
				stMyAvaStats[slot]->setText(epro::format(
					L"EXP +{:.0f}%  \u2022  SS +{:.0f}%  \u2022  Luck +{:.0f}%",
					a.totalExp, a.totalSS, a.totalLuck
				).c_str());
			}
			if(stMyAvaOrigin[slot]) {
				stMyAvaOrigin[slot]->setText(a.origen.empty() ? L"ORIGEN: -" : a.origen.c_str());
			}
		} else {
			if(wMyAvaCards[slot]) wMyAvaCards[slot]->setVisible(false);
		}
	}
	if(stMyAvaPage) {
		stMyAvaPage->setText(epro::format(L"P\u00E1gina {} / {}  ({} avatares)", myAvaPage + 1, totalPages, (int)profileAvatars.size()).c_str());
	}
	if(btnMyAvaPrev) btnMyAvaPrev->setEnabled(myAvaPage > 0);
	if(btnMyAvaNext) btnMyAvaNext->setEnabled(myAvaPage + 1 < totalPages);
	ResizeEconomyScreens();
}

void Game::ActivateAvatarIdx(int slotIdx) {
	int pos = myAvaPage * 10 + slotIdx;
	if(pos < 0 || pos >= (int)profileAvatars.size()) return;
	const auto& a = profileAvatars[pos];
	if(a.esActivo) return;
	nlohmann::json body;
	body["usuarioAvatarId"] = a.usuarioAvatarId;
	auto resp = CallSessionApi("/api/profile/avatar/activate", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		OpenProfileAvatars();
		FetchLobbyStatsAsync();
	} else {
		PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo activar el avatar.")));
	}
}

void Game::OpenEventsHub() {
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();
	ResizeEconomyScreens();
	wEventsHub->setVisible(true);
}

void Game::OpenAttendanceEvent() {
	HideAllEcosystemScreens();
	if(wAttendanceEvent) wAttendanceEvent->setVisible(true);
	LoadAttendanceEvent();
}

void Game::LoadAttendanceEvent() {
	auto resp = CallSessionApi("/api/events/attendance", sessionToken);
	if(!resp.contains("success") || !resp["success"].is_boolean() || !resp["success"].get<bool>()) {
		if(stAttendanceStatus) {
			stAttendanceStatus->setText(L"No hay evento de asistencia activo este mes.");
			stAttendanceStatus->setOverrideColor(irr::video::SColor(255, 248, 113, 113));
		}
		return;
	}
	int npcHoy = SafeJsonInt(resp, "npcHoy", 0);
	int pvpHoy = SafeJsonInt(resp, "pvpHoy", 0);
	bool yaReclamoHoy = resp.contains("yaReclamoHoy") && resp["yaReclamoHoy"].is_boolean() && resp["yaReclamoHoy"].get<bool>();
	int diasReclamados = SafeJsonInt(resp, "maxDiaReclamado", 0);
	if(stAttendanceStatus) {
		stAttendanceStatus->setText(epro::format(L"Progreso de hoy: {} NPC | {} PvP  |  D\u00EDas reclamados: {}/15{}",
			npcHoy, pvpHoy, diasReclamados, yaReclamoHoy ? L"  (Ya reclamaste hoy)" : L"").c_str());
		stAttendanceStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
	}
	if(resp.contains("dias") && resp["dias"].is_array()) {
		for(const auto& p : resp["dias"]) {
			int dia = SafeJsonInt(p, "dia", 0);
			if(dia < 1 || dia > 15) continue;
			int idx = dia - 1;
			std::string tipo = SafeJsonStr(p, "tipo", "");
			std::string titulo = SafeJsonStr(p, "titulo", "");
			uint32_t passcode = (uint32_t)SafeJsonInt(p, "passcode", 0);
			int reqNpc = SafeJsonInt(p, "reqNpc", 0);
			int reqPvp = SafeJsonInt(p, "reqPvp", 0);
			std::string estado = SafeJsonStr(p, "estado", "BLOQUEADO");
			bool reclamado = (estado == "RECLAMADO");
			bool disponible = (estado == "DISPONIBLE");
			if(stAttendanceDayReward[idx]) stAttendanceDayReward[idx]->setText(BufferIO::DecodeUTF8(titulo).c_str());
			if(stAttendanceDayReq[idx]) stAttendanceDayReq[idx]->setText(epro::format(L"Req: {} NPC / {} PvP", reqNpc, reqPvp).c_str());
			if(imgAttendanceDayIcon[idx]) {
				attendanceCardCodes[idx] = (tipo == "CARTA") ? passcode : 0;
				if(tipo == "CARTA" && passcode > 0) {
					auto tex = imageManager.GetTextureCard(passcode, ART, false, true);
					imgAttendanceDayIcon[idx]->setImage(tex ? tex : imageManager.tCover[0]);
				} else if(tipo == "CARTA_RARA" || tipo == "CARTA_SR") {
					imgAttendanceDayIcon[idx]->setImage(imageManager.tCover[0]);
				} else {
					const char* texPath = "textures/boosters/starships.png";
					if(tipo == "ORBE") texPath = "textures/orbs/orb_luz.png";
					else if(tipo == "VIP") texPath = "textures/vip/vip_bronce.png";
					else if(tipo == "POTENCIADOR") texPath = "textures/boosters/exp.png";
					bool oldMip = driver->getTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS); driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, false); if(auto t = driver->getTexture(texPath)) imgAttendanceDayIcon[idx]->setImage(t); driver->setTextureCreationFlag(irr::video::ETCF_CREATE_MIP_MAPS, oldMip);
				}
			}
			if(btnAttendanceDayClaim[idx]) {
				if(reclamado) {
					btnAttendanceDayClaim[idx]->setText(L"Reclamado");
					btnAttendanceDayClaim[idx]->setEnabled(false);
					btnAttendanceDayClaim[idx]->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
				} else if(disponible) {
					btnAttendanceDayClaim[idx]->setText(L"Reclamar");
					btnAttendanceDayClaim[idx]->setEnabled(true);
					btnAttendanceDayClaim[idx]->setOverrideColor(irr::video::SColor(255, 250, 204, 21));
				} else {
					btnAttendanceDayClaim[idx]->setText(L"Bloqueado");
					btnAttendanceDayClaim[idx]->setEnabled(false);
					btnAttendanceDayClaim[idx]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
				}
			}
		}
	}
	ResizeEconomyScreens();
}

void Game::ClaimAttendanceDay(int dia) {
	try {
		nlohmann::json body;
		body["dia"] = dia;
		auto resp = CallSessionApi("/api/events/attendance/claim", sessionToken, body.dump());
		if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
			std::string msg = SafeJsonStr(resp, "mensaje", "¡Premio reclamado! Revisa tu Buzón.");
			if(stAttendanceStatus) { stAttendanceStatus->setText(BufferIO::DecodeUTF8(msg).c_str()); stAttendanceStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153)); }
		} else {
			std::string err = SafeJsonStr(resp, "error", "No se pudo reclamar.");
			if(stAttendanceStatus) { stAttendanceStatus->setText(BufferIO::DecodeUTF8(err).c_str()); stAttendanceStatus->setOverrideColor(irr::video::SColor(255, 248, 113, 113)); }
		}
		LoadAttendanceEvent();
	} catch(...) {
		if(stAttendanceStatus) { stAttendanceStatus->setText(L"Error al reclamar recompensa. Intenta de nuevo."); stAttendanceStatus->setOverrideColor(irr::video::SColor(255, 248, 113, 113)); }
	}
}

void Game::OpenOrbsEvent() {
	HideAllEcosystemScreens();
	auto resp = CallSessionApi("/api/events/orbs", sessionToken);
	for(int i = 0; i < 9; ++i) orbCounts[i] = 0;
	static const char* attrKeys[9] = { "OSCURIDAD", "LUZ", "TIERRA", "AGUA", "FUEGO", "VIENTO", "DIVINO", "MAGIA", "TRAMPA" };
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		if(resp.contains("evento") && resp["evento"].is_object()) {
			if(stOrbsStatus) {
				stOrbsStatus->setText(L"ACTIVO");
				stOrbsStatus->setOverrideColor(irr::video::SColor(255, 52, 211, 153));
			}
		} else if(stOrbsStatus) {
			stOrbsStatus->setText(L"Pausado (Canje abierto)");
			stOrbsStatus->setOverrideColor(irr::video::SColor(255, 251, 191, 36));
		}
		if(resp.contains("orbs") && resp["orbs"].is_array()) {
			for(const auto& o : resp["orbs"]) {
				std::string at = SafeJsonStr(o, "atributo", "");
				int cnt = SafeJsonInt(o, "cantidad", 0);
				for(int i = 0; i < 9; ++i) {
					if(at == attrKeys[i]) { orbCounts[i] = cnt; break; }
				}
			}
		}
	}
	for(int i = 0; i < 9; ++i) {
		if(stOrbCounts[i]) stOrbCounts[i]->setText(epro::format(L"{} Orbes", orbCounts[i]).c_str());
	}
	if(imgOrbRewardCard) imgOrbRewardCard->setVisible(false);
	if(stOrbRewardInfo) stOrbRewardInfo->setText(L"Selecciona un atributo y rareza para canjear.");
	RefreshOrbsSelection();
	ResizeEconomyScreens();
	wOrbsEvent->setVisible(true);
}

void Game::RefreshOrbsSelection() {
	static const wchar_t* attrNames[9] = { L"OSCURIDAD", L"LUZ", L"TIERRA", L"AGUA", L"FUEGO", L"VIENTO", L"DIVINO", L"MAGIA", L"TRAMPA" };
	static const wchar_t* rarNames[5] = { L"Com\u00FAn", L"Rara", L"Super Rara", L"Ultra Rara", L"Secreta" };
	static const int rarCosts[5] = { 10, 25, 60, 120, 250 };
	if(selectedOrbAttr < 0 || selectedOrbAttr >= 9 || selectedOrbAttr == 6) selectedOrbAttr = 0;
	if(selectedOrbRar < 0 || selectedOrbRar >= 5) selectedOrbRar = 0;
	for(int i = 0; i < 9; ++i) {
		if(btnOrbSelect[i]) {
			if(i == 6) {
				btnOrbSelect[i]->setEnabled(false);
				btnOrbSelect[i]->setText(L"Deshabilitado");
			} else {
				btnOrbSelect[i]->setEnabled(true);
				btnOrbSelect[i]->setText(i == selectedOrbAttr ? L"Seleccionado" : L"Elegir");
			}
		}
	}
	if(stOrbsSelInfo) {
		stOrbsSelInfo->setText(epro::format(L"Atributo: {} ({} disp.)\nRareza: {} | Costo: {} Orbes",
			attrNames[selectedOrbAttr], orbCounts[selectedOrbAttr], rarNames[selectedOrbRar], rarCosts[selectedOrbRar]).c_str());
	}
}

void Game::AnnounceRoomWhatsApp() {
	if(!isLoggedIn || sessionToken.empty()) {
		PopupMessage(L"Debes iniciar sesi\u00F3n para publicar tu sala.", L"WhatsApp");
		return;
	}
	auto extractField = [](const std::wstring& src, const std::wstring& prefix, const std::wstring& fallback) -> std::string {
		auto pos = src.find(prefix);
		if(pos == std::wstring::npos) return BufferIO::EncodeUTF8(fallback);
		pos += prefix.size();
		auto endPos = src.find(L'\n', pos);
		std::wstring val = (endPos == std::wstring::npos) ? src.substr(pos) : src.substr(pos, endPos - pos);
		while(!val.empty() && (val.front() == L' ' || val.front() == L'\r')) val.erase(val.begin());
		while(!val.empty() && (val.back() == L' ' || val.back() == L'\r')) val.pop_back();
		return BufferIO::EncodeUTF8(val.empty() ? fallback : val);
	};
	std::wstring r1 = stHostPrepRule ? stHostPrepRule->getText() : L"";
	std::wstring r2 = stHostPrepRule2 ? stHostPrepRule2->getText() : L"";
	std::string banlist = extractField(r1, L"Lista de Prohibidas:", L"2026.10 TCG");
	std::string permitidas = extractField(r1, L"Cartas Permitidas:", L"OCG/TCG");
	std::string teamFmt = BufferIO::EncodeUTF8(epro::format(L"{} vs {}", (int)dInfo.team1, (int)dInfo.team2));
	std::string matchFmt = extractField(r1, L"Modo de Duelo:", L"Mejor de 1");
	std::string modo = teamFmt + " | " + matchFmt;
	std::string tiempo = extractField(r1, L"Tiempo L\u00EDmite:", epro::format(L"{}s", dInfo.time_limit));
	std::string lp = extractField(r2, L"Puntos de Vida Iniciales:", L"8000");
	std::string tipo = currentRoomIsSinLimite ? "Duelo Sin L\xC3\xADmite (Sin premios)" : (currentRoomIsRanked ? "Ranked (Con EXP/SS)" : "Amistoso (Sin premios)");
	bool tienePass = (ebServerPass && !std::wstring(ebServerPass->getText()).empty());
	nlohmann::json body = {
		{"tipo", tipo},
		{"modo", modo},
		{"banlist", banlist},
		{"permitidas", permitidas},
		{"tiempo", tiempo},
		{"lp", lp},
		{"nivelMin", currentRoomMinLv},
		{"nivelMax", currentRoomMaxLv},
		{"tienePass", tienePass}
	};
	if(btnHostPrepWaPublish) btnHostPrepWaPublish->setEnabled(false);
	auto resp = CallSessionApi("/api/duel/announce-whatsapp", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		if(btnHostPrepWaPublish) btnHostPrepWaPublish->setText(L"Publicado \u2713");
		PopupMessage(L"\u00A1Sala publicada en el grupo de WhatsApp!", L"WhatsApp");
	} else {
		if(btnHostPrepWaPublish) btnHostPrepWaPublish->setEnabled(true);
		std::wstring err = BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo publicar la sala en WhatsApp."));
		PopupMessage(err, L"WhatsApp");
	}
}

void Game::ExchangeSelectedOrbs() {
	static const char* attrKeys[9] = { "OSCURIDAD", "LUZ", "TIERRA", "AGUA", "FUEGO", "VIENTO", "DIVINO", "MAGIA", "TRAMPA" };
	static const char* rarKeys[5] = { "Comun", "Rara", "Super Rara", "Ultra Rara", "Secreta" };
	if(selectedOrbAttr < 0 || selectedOrbAttr >= 9 || selectedOrbRar < 0 || selectedOrbRar >= 5) return;
	if(selectedOrbAttr == 6) {
		PopupMessage(L"Orbes de Esencia", L"El canje de Orbes DIVINO est\u00E1 deshabilitado.");
		return;
	}
	nlohmann::json body = { {"atributo", attrKeys[selectedOrbAttr]}, {"rareza", rarKeys[selectedOrbRar]} };
	auto resp = CallSessionApi("/api/events/orbs/exchange", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		int rem = SafeJsonInt(resp, "orbesRestantes", 0);
		orbCounts[selectedOrbAttr] = rem;
		if(stOrbCounts[selectedOrbAttr]) stOrbCounts[selectedOrbAttr]->setText(epro::format(L"{} Orbes", rem).c_str());
		uint32_t code = (uint32_t)SafeJsonInt(resp, "passcode", 0);
		std::wstring cName = BufferIO::DecodeUTF8(SafeJsonStr(resp, "nombre", ""));
		std::wstring cRar = BufferIO::DecodeUTF8(SafeJsonStr(resp, "rareza", ""));
		orbRewardCardCode = code;
		if(imgOrbRewardCard) {
			auto tex = code > 0 ? imageManager.GetTextureCard(code, ART, false, true) : imageManager.tCover[0];
			imgOrbRewardCard->setImage(tex ? tex : imageManager.tCover[0]);
			imgOrbRewardCard->setVisible(true);
		}
		if(stOrbRewardInfo) {
			stOrbRewardInfo->setText(epro::format(L"\u00A1Canje exitoso!\n{}\n[{}]\nEnviada a tu inventario.", cName, cRar).c_str());
		}
		RefreshOrbsSelection();
	} else {
		PopupMessage(L"Orbes de Esencia", BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo realizar el canje.")));
	}
}

void Game::OpenEventsMenu(int eventoId) {
	HideAllEcosystemScreens();
	std::string ep = eventoId > 0 ? epro::format("/api/events/puzzles?eventoId={}", eventoId) : "/api/events/puzzles";
	auto resp = CallSessionApi(ep, sessionToken);
	eventIds.clear();
	if(cbEventsSelect) cbEventsSelect->clear();
	selectedEventId = 0;

	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		int selId = 0;
		if(resp.contains("selected") && resp["selected"].is_object())
			selId = SafeJsonInt(resp["selected"], "Id", 0);
		selectedEventId = selId;
		if(resp.contains("eventos") && resp["eventos"].is_array()) {
			int selIdx = 0;
			for(size_t i = 0; i < resp["eventos"].size(); ++i) {
				const auto& ev = resp["eventos"][i];
				int id = SafeJsonInt(ev, "Id", 0);
				eventIds.push_back(id);
				if(id == selId) selIdx = (int)i;
				if(cbEventsSelect) {
					cbEventsSelect->addItem(epro::format(
						L"{} ({})",
						BufferIO::DecodeUTF8(SafeJsonStr(ev, "Titulo", "")),
						BufferIO::DecodeUTF8(SafeJsonStr(ev, "EstadoActual", ""))
					).c_str());
				}
			}
			if(cbEventsSelect && !eventIds.empty()) cbEventsSelect->setSelected(selIdx);
		}

		std::string carpeta = "evento_1";
		std::string estadoActual = "ACTIVO";
		int uniqueCount = 0;
		int totalCount = 0;
		if(resp.contains("selected") && resp["selected"].is_object()) {
			const auto& s = resp["selected"];
			carpeta = SafeJsonStr(s, "CarpetaAssets", "evento_1");
			estadoActual = SafeJsonStr(s, "EstadoActual", "ACTIVO");
			if(stEventsPuzzleTitle) stEventsPuzzleTitle->setText(BufferIO::DecodeUTF8(SafeJsonStr(s, "Titulo", "Rompecabezas")).c_str());
			if(stEventsStatusBadge) {
				stEventsStatusBadge->setText(BufferIO::DecodeUTF8(estadoActual).c_str());
				stEventsStatusBadge->setOverrideColor(estadoActual == "ACTIVO" ? irr::video::SColor(255, 52, 211, 153) : irr::video::SColor(255, 239, 68, 68));
				stEventsStatusBadge->setBackgroundColor(estadoActual == "ACTIVO" ? irr::video::SColor(200, 6, 78, 59) : irr::video::SColor(200, 127, 29, 29));
			}

			auto fmtDate = [](const std::string& ds) -> std::wstring {
				if(ds.length() >= 16) {
					std::string d = ds.substr(8, 2);
					std::string m = ds.substr(5, 2);
					std::string y = ds.substr(0, 4);
					std::string t = ds.substr(11, 5);
					return BufferIO::DecodeUTF8(d + "/" + m + "/" + y + " " + t);
				}
				return L"—";
			};
			std::string fIni = SafeJsonStr(s, "FechaInicio", "");
			std::string fFin = SafeJsonStr(s, "FechaFin", "");
			if(stEventsDates) {
				stEventsDates->setText(epro::format(L"Inicio: {} \u2022 Fin: {}", fmtDate(fIni), fmtDate(fFin)).c_str());
			}

			std::unordered_map<int, int> pMap;
			if(resp.contains("pieces") && resp["pieces"].is_array()) {
				for(const auto& pc : resp["pieces"]) {
					int num = SafeJsonInt(pc, "NumeroPieza", 0);
					int qty = SafeJsonInt(pc, "Cantidad", 0);
					if(num > 0) pMap[num] = qty;
				}
			}

			for(int i = 1; i <= 20; ++i) {
				int qty = pMap[i];
				if(qty > 0) { uniqueCount++; totalCount += qty; }
				int idx = i - 1;
				if(imgPuzzleCells[idx]) {
					auto tex = LoadPuzzlePieceTexture(carpeta, i);
					if(tex) imgPuzzleCells[idx]->setImage(tex);
					if(qty > 0) {
						imgPuzzleCells[idx]->setColor(irr::video::SColor(255, 255, 255, 255));
						if(stPieceNums[idx]) {
							stPieceNums[idx]->setBackgroundColor(irr::video::SColor(220, 16, 185, 129));
							stPieceNums[idx]->setOverrideColor(irr::video::SColor(255, 255, 255, 255));
						}
						if(stPieceQtys[idx]) {
							if(qty > 1) {
								stPieceQtys[idx]->setText(epro::format(L"x{}", qty).c_str());
								stPieceQtys[idx]->setVisible(true);
							} else {
								stPieceQtys[idx]->setVisible(false);
							}
						}
					} else {
						imgPuzzleCells[idx]->setColor(irr::video::SColor(180, 45, 45, 45));
						if(stPieceNums[idx]) {
							stPieceNums[idx]->setBackgroundColor(irr::video::SColor(180, 20, 25, 35));
							stPieceNums[idx]->setOverrideColor(irr::video::SColor(255, 148, 163, 184));
						}
						if(stPieceQtys[idx]) stPieceQtys[idx]->setVisible(false);
					}
				}
			}
			if(stEventsProgress) {
				stEventsProgress->setText(epro::format(L"{}/20 piezas \u00FAnicas \u2022 Total fichas: {}", uniqueCount, totalCount).c_str());
			}
		}

		// Top 10
		int myUserId = resp.value("userId", 0);
		bool myClaim = false;
		bool hasOpenSlot = false;
		for(int r = 0; r < 10; ++r) {
			if(stTop10RowPos[r]) stTop10RowPos[r]->setText(epro::format(L"#{}", r + 1).c_str());
			if(stTop10RowPrize[r]) stTop10RowPrize[r]->setText(L"—");
			if(stTop10RowUser[r]) {
				stTop10RowUser[r]->setText(L"Disponible");
				stTop10RowUser[r]->setOverrideColor(irr::video::SColor(255, 100, 116, 139));
			}
		}
		if(resp.contains("top10") && resp["top10"].is_array()) {
			const auto& tList = resp["top10"];
			for(size_t i = 0; i < tList.size() && i < 10; ++i) {
				const auto& t = tList[i];
				int pos = SafeJsonInt(t, "Posicion", (int)i + 1);
				int r = pos - 1;
				if(r >= 0 && r < 10) {
					std::string premio = SafeJsonStr(t, "PremioTexto", "—");
					std::string usuario = SafeJsonStr(t, "UsuarioNombre", "");
					int uId = SafeJsonInt(t, "UsuarioId", 0);
					if(stTop10RowPrize[r]) stTop10RowPrize[r]->setText(BufferIO::DecodeUTF8(premio).c_str());
					if(!usuario.empty() && uId > 0) {
						if(stTop10RowUser[r]) {
							stTop10RowUser[r]->setText(BufferIO::DecodeUTF8(usuario).c_str());
							stTop10RowUser[r]->setOverrideColor(irr::video::SColor(255, 110, 231, 183));
						}
						if(uId == myUserId) myClaim = true;
					} else {
						hasOpenSlot = true;
						if(stTop10RowUser[r]) {
							stTop10RowUser[r]->setText(L"Disponible");
							stTop10RowUser[r]->setOverrideColor(irr::video::SColor(255, 100, 116, 139));
						}
					}
				}
			}
		}

		bool isActive = (estadoActual == "ACTIVO");
		bool isFinished = (estadoActual == "FINALIZADO" || estadoActual == "INACTIVO");

		if(btnEventsClaimTop) btnEventsClaimTop->setEnabled(true);
		if(btnEventsExchange) btnEventsExchange->setEnabled(true);

		if(stEventsHint) {
			if(myClaim) {
				stEventsHint->setText(L"\u00A1Ya reclamaste tu puesto en el Top 10 de este evento!");
			} else if(isActive && uniqueCount < 20) {
				stEventsHint->setText(epro::format(L"Te faltan {} pieza(s) distinta(s) para habilitar el reclamo del Top 10.", 20 - uniqueCount).c_str());
			} else if(isActive && !hasOpenSlot) {
				stEventsHint->setText(L"Los 10 puestos del Top ya fueron reclamados. Al finalizar podr\u00E1s canjear tus fichas por StarShips.");
			} else if(isFinished && totalCount > 0) {
				stEventsHint->setText(epro::format(L"El evento finaliz\u00F3: puedes canjear tus {} ficha(s) por {} StarShips.", totalCount, totalCount * 100).c_str());
			} else {
				stEventsHint->setText(L"");
			}
		}
	}
	ResizeEconomyScreens();
	wEventsMenu->setVisible(true);
}

void Game::ClaimEventsTopReward() {
	if(selectedEventId <= 0) return;
	nlohmann::json body;
	body["eventoId"] = selectedEventId;
	auto resp = CallSessionApi("/api/events/puzzles/claim-top", sessionToken, body.dump());
	PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
	OpenEventsMenu(selectedEventId);
}

void Game::RequestExchangeEventPieces() {
	if(selectedEventId <= 0) return;
	pendingConfirmType = 9;
	pendingConfirmId = selectedEventId;
	if(btnConfirmYes) btnConfirmYes->setText(L"Confirmar");
	if(btnConfirmNo) btnConfirmNo->setVisible(true);
	stConfirmPurchaseTitle->setText(L"CANJEAR FICHAS");
	stConfirmPurchaseMsg->setText(L"\u00BFCambiar tus fichas sobrantes de este evento por 100 StarShips cada una?");
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::OpenRankingMenu() {
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();

	rankPvpItems.clear();
	auto pvpResp = CallSessionApi("/api/ranking/pvp", sessionToken);
	if(pvpResp.value("success", false)) {
		if(stRankPvpTitle) {
			std::wstring sName = (pvpResp.contains("temporada") && pvpResp["temporada"].is_object())
				? BufferIO::DecodeUTF8(SafeJsonStr(pvpResp["temporada"], "nombre", ""))
				: L"";
			stRankPvpTitle->setText(sName.empty() ? L"RANKING PVP (TEMPORADA)" : epro::format(L"RANKING PVP - {}", sName).c_str());
		}
		if(pvpResp.contains("players") && pvpResp["players"].is_array()) {
			for(const auto& p : pvpResp["players"]) {
				RankPvpItem it;
				it.pos = SafeJsonInt(p, "posicion", (int)rankPvpItems.size() + 1);
				it.user = BufferIO::DecodeUTF8(SafeJsonStr(p, "usuario", ""));
				it.rango = BufferIO::DecodeUTF8(SafeJsonStr(p, "rangoPvP", "Bronce"));
				it.pts = SafeJsonInt(p, "puntosPvP", 0);
				rankPvpItems.push_back(it);
			}
		}
	}

	rankLvlItems.clear();
	auto lvlResp = CallSessionApi("/api/ranking", sessionToken);
	if(lvlResp.value("success", false) && lvlResp.contains("players") && lvlResp["players"].is_array()) {
		for(const auto& p : lvlResp["players"]) {
			RankLvlItem it;
			it.pos = SafeJsonInt(p, "posicion", (int)rankLvlItems.size() + 1);
			it.user = BufferIO::DecodeUTF8(SafeJsonStr(p, "usuario", ""));
			it.nivel = SafeJsonInt(p, "nivel", 1);
			it.exp = SafeJsonInt64(p, "exp", 0);
			rankLvlItems.push_back(it);
		}
	}

	rankPvpPage = 0;
	rankLvlPage = 0;
	RefreshRankingPvpPage();
	RefreshRankingLvlPage();
	ResizeEconomyScreens();
	if(wRankingMenu) wRankingMenu->setVisible(true);
}

void Game::RefreshRankingPvpPage() {
	int totalPages = std::max(1, ((int)rankPvpItems.size() + 9) / 10);
	if(rankPvpPage >= totalPages) rankPvpPage = totalPages - 1;
	if(rankPvpPage < 0) rankPvpPage = 0;
	for(int r = 0; r < 10; ++r) {
		int idx = rankPvpPage * 10 + r;
		if(idx < (int)rankPvpItems.size()) {
			const auto& it = rankPvpItems[idx];
			if(stRankPvpPos[r]) { stRankPvpPos[r]->setText(epro::format(L"#{}", it.pos).c_str()); stRankPvpPos[r]->setVisible(true); }
			if(stRankPvpUser[r]) { stRankPvpUser[r]->setText(it.user.c_str()); stRankPvpUser[r]->setVisible(true); }
			if(stRankPvpRank[r]) { stRankPvpRank[r]->setText(epro::format(L"{} ({} pts)", it.rango, it.pts).c_str()); stRankPvpRank[r]->setVisible(true); }
		} else {
			if(stRankPvpPos[r]) stRankPvpPos[r]->setVisible(false);
			if(stRankPvpUser[r]) stRankPvpUser[r]->setVisible(false);
			if(stRankPvpRank[r]) stRankPvpRank[r]->setVisible(false);
		}
	}
	if(stRankPvpPage) stRankPvpPage->setText(epro::format(L"P\u00E1gina {} / {}", rankPvpPage + 1, totalPages).c_str());
	if(btnRankPvpPrev) btnRankPvpPrev->setEnabled(rankPvpPage > 0);
	if(btnRankPvpNext) btnRankPvpNext->setEnabled(rankPvpPage + 1 < totalPages);
}

void Game::RefreshRankingLvlPage() {
	int totalPages = std::max(1, ((int)rankLvlItems.size() + 9) / 10);
	if(rankLvlPage >= totalPages) rankLvlPage = totalPages - 1;
	if(rankLvlPage < 0) rankLvlPage = 0;
	for(int r = 0; r < 10; ++r) {
		int idx = rankLvlPage * 10 + r;
		if(idx < (int)rankLvlItems.size()) {
			const auto& it = rankLvlItems[idx];
			if(stRankLvlPos[r]) { stRankLvlPos[r]->setText(epro::format(L"#{}", it.pos).c_str()); stRankLvlPos[r]->setVisible(true); }
			if(stRankLvlUser[r]) { stRankLvlUser[r]->setText(it.user.c_str()); stRankLvlUser[r]->setVisible(true); }
			if(stRankLvlLevel[r]) { stRankLvlLevel[r]->setText(epro::format(L"Nv. {}", it.nivel).c_str()); stRankLvlLevel[r]->setVisible(true); }
		} else {
			if(stRankLvlPos[r]) stRankLvlPos[r]->setVisible(false);
			if(stRankLvlUser[r]) stRankLvlUser[r]->setVisible(false);
			if(stRankLvlLevel[r]) stRankLvlLevel[r]->setVisible(false);
		}
	}
	if(stRankLvlPage) stRankLvlPage->setText(epro::format(L"P\u00E1gina {} / {}", rankLvlPage + 1, totalPages).c_str());
	if(btnRankLvlPrev) btnRankLvlPrev->setEnabled(rankLvlPage > 0);
	if(btnRankLvlNext) btnRankLvlNext->setEnabled(rankLvlPage + 1 < totalPages);
}

void Game::OpenClansMenu(const std::wstring& search) {
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();

	std::string q = "";
	if(!search.empty()) {
		std::string utf8 = BufferIO::EncodeUTF8(search);
		q = "?search=" + utf8;
	}
	auto resp = CallSessionApi("/api/clans" + q, sessionToken);
	clanList.clear();
	myClanId = 0;
	myClanIsLeader = false;
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		if(resp.contains("userState") && resp["userState"].is_object())
			myClanId = SafeJsonInt(resp["userState"], "MiClanId", 0);
		if(resp.contains("clans") && resp["clans"].is_array()) {
			for(const auto& c : resp["clans"]) {
				ClanListItem it;
				it.id = SafeJsonInt(c, "Id", 0);
				it.nombre = BufferIO::DecodeUTF8(SafeJsonStr(c, "Nombre", ""));
				it.lider = BufferIO::DecodeUTF8(SafeJsonStr(c, "LiderUsuario", ""));
				it.nivel = SafeJsonInt(c, "Nivel", 1);
				it.miembros = SafeJsonInt(c, "TotalMiembros", 0);
				it.maxMiembros = SafeJsonInt(c, "MaxMiembros", 30);
				it.nivelMin = SafeJsonInt(c, "NivelMinimoIngreso", 1);
				it.expPct = c.value("PorcentajeExp", 0.0);
				it.ssPct = c.value("PorcentajeStarShips", 0.0);
				it.luckPct = c.value("PorcentajeSuerte", 0.0);
				it.expProgreso = c.value("ExpProgresoNivel", c.value("Experiencia", 0LL));
				it.expParaSubir = c.value("ExpParaSubir", c.value("ExpSiguienteNivel", 2500LL));
				it.pctNivel = c.value("PorcentajeNivel", 0.0);
				it.duelosClan = SafeJsonInt(c, "DuelosClan", 0);
				it.victoriasClan = SafeJsonInt(c, "VictoriasClan", 0);
				it.derrotasClan = SafeJsonInt(c, "DerrotasClan", 0);
				it.winRateClan = c.value("WinRateClan", 0.0);
				it.solicitudPendiente = c.value("SolicitudPendiente", false);
				clanList.push_back(it);
			}
		}
	}
	if(btnClanMyClan) btnClanMyClan->setEnabled(myClanId > 0);
	if(btnClanCreateOpen) btnClanCreateOpen->setEnabled(myClanId == 0);

	clanPage = 0;
	RefreshClansPage();
	ResizeEconomyScreens();
	wClansMenu->setVisible(true);
}

void Game::RefreshClansPage() {
	int total = (int)clanList.size();
	int totalPages = std::max(1, (total + 5) / 6);
	if(clanPage >= totalPages) clanPage = totalPages - 1;
	if(clanPage < 0) clanPage = 0;

	if(stClansTotal) stClansTotal->setText(epro::format(L"Total: {} clan(es)", total).c_str());
	if(stClansPage) stClansPage->setText(epro::format(L"P\u00E1gina {} de {}", clanPage + 1, totalPages).c_str());
	if(btnClansPrev) btnClansPrev->setEnabled(clanPage > 0);
	if(btnClansNext) btnClansNext->setEnabled(clanPage + 1 < totalPages);

	int startIdx = clanPage * 6;
	for(int r = 0; r < 6; ++r) {
		int idx = startIdx + r;
		if(idx < total) {
			const auto& it = clanList[idx];
			if(stClanRowName[r]) {
				stClanRowName[r]->setText(epro::format(L"{}\nL\u00EDder: {}", it.nombre, it.lider).c_str());
				stClanRowName[r]->setVisible(true);
			}
			if(stClanRowDuels[r]) {
				stClanRowDuels[r]->setText(epro::format(L"{} ({}V/{}D)\nWR: {:.1f}%", it.duelosClan, it.victoriasClan, it.derrotasClan, it.winRateClan).c_str());
				stClanRowDuels[r]->setVisible(true);
			}
			if(stClanRowLevel[r]) {
				if(it.nivel >= 50) {
					stClanRowLevel[r]->setText(L"Nv. 50 / 50\nEXP: M\u00C1X");
				} else {
					stClanRowLevel[r]->setText(epro::format(L"Nv. {} / 50\n{} / {} ({:.1f}%)", it.nivel, it.expProgreso, it.expParaSubir, it.pctNivel).c_str());
				}
				stClanRowLevel[r]->setVisible(true);
			}
			if(stClanRowMembers[r]) {
				stClanRowMembers[r]->setText(epro::format(L"{}/{}", it.miembros, it.maxMiembros).c_str());
				stClanRowMembers[r]->setVisible(true);
			}
			if(stClanRowMinLevel[r]) {
				stClanRowMinLevel[r]->setText(epro::format(L"Nv. {}", it.nivelMin).c_str());
				stClanRowMinLevel[r]->setVisible(true);
			}
			if(stClanRowBonus[r]) {
				stClanRowBonus[r]->setText(epro::format(L"+{:.1f}% EXP", it.expPct).c_str());
				stClanRowBonus[r]->setVisible(true);
			}
			if(btnClanRowView[r]) {
				btnClanRowView[r]->setText(L"Ver Clan");
				btnClanRowView[r]->setVisible(true);
			}
			if(btnClanRowReq[r]) {
				btnClanRowReq[r]->setVisible(true);
				if(myClanId > 0) {
					btnClanRowReq[r]->setEnabled(false);
					btnClanRowReq[r]->setText(myClanId == it.id ? L"Mi Clan" : L"Ya en Clan");
				} else if(it.solicitudPendiente) {
					btnClanRowReq[r]->setEnabled(false);
					btnClanRowReq[r]->setText(L"Pendiente");
				} else if(it.miembros >= it.maxMiembros) {
					btnClanRowReq[r]->setEnabled(false);
					btnClanRowReq[r]->setText(L"Lleno");
				} else {
					btnClanRowReq[r]->setEnabled(true);
					btnClanRowReq[r]->setText(L"Solicitar");
				}
			}
		} else {
			if(stClanRowName[r]) stClanRowName[r]->setVisible(false);
			if(stClanRowDuels[r]) stClanRowDuels[r]->setVisible(false);
			if(stClanRowLevel[r]) stClanRowLevel[r]->setVisible(false);
			if(stClanRowMembers[r]) stClanRowMembers[r]->setVisible(false);
			if(stClanRowMinLevel[r]) stClanRowMinLevel[r]->setVisible(false);
			if(stClanRowBonus[r]) stClanRowBonus[r]->setVisible(false);
			if(btnClanRowView[r]) btnClanRowView[r]->setVisible(false);
			if(btnClanRowReq[r]) btnClanRowReq[r]->setVisible(false);
		}
	}
}

void Game::OpenClanDetail(int clanId) {
	if(clanId <= 0) return;
	currentViewingClanId = clanId;
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();

	auto resp = CallSessionApi(epro::format("/api/clans/{}", clanId), sessionToken);
	clanRequests.clear();
	clanMembers.clear();
	myClanIsLeader = false;

	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		const auto& c = resp["clan"];
		myClanIsLeader = resp.value("esLider", false);
		std::wstring clanNom = BufferIO::DecodeUTF8(SafeJsonStr(c, "Nombre", ""));
		int lvl = SafeJsonInt(c, "Nivel", 1);
		int miemb = SafeJsonInt(c, "TotalMiembros", 1);
		int maxM = SafeJsonInt(c, "MaxMiembros", 30);
		long long expActual = c.value("ExpProgresoNivel", c.value("Experiencia", 0LL));
		long long expSiguiente = c.value("ExpParaSubir", c.value("ExpSiguienteNivel", 2500LL));
		double pctNivel = c.value("PorcentajeNivel", 0.0);
		int duelosClan = SafeJsonInt(c, "DuelosClan", 0);
		int victoriasClan = SafeJsonInt(c, "VictoriasClan", 0);
		int derrotasClan = SafeJsonInt(c, "DerrotasClan", 0);
		double winRateClan = c.value("WinRateClan", 0.0);
		int minLvl = SafeJsonInt(c, "NivelMinimoIngreso", 1);
		double expP = c.value("PorcentajeExp", 0.0);
		double ssP = c.value("PorcentajeStarShips", 0.0);
		double luckP = c.value("PorcentajeSuerte", 0.0);
		std::wstring desc = BufferIO::DecodeUTF8(SafeJsonStr(c, "Descripcion", ""));

		if(stClanDetailTitle) stClanDetailTitle->setText(epro::format(L"Clan: {}", clanNom).c_str());
		if(stClanDetailDesc) stClanDetailDesc->setText(L"Gestiona tu clan, miembros, solicitudes y bonificaciones.");

		if(stClanDetailName) stClanDetailName->setText(clanNom.c_str());
		if(stClanDetailBadges) stClanDetailBadges->setText(epro::format(L"[Nv. {} / 50]  [{}/{} miembros]", lvl, miemb, maxM).c_str());
		if(stClanDetailSummary) stClanDetailSummary->setText(desc.c_str());
		if(stClanDetailBonuses) stClanDetailBonuses->setText(epro::format(L"Bonificaciones: EXP +{:.1f}% \u2022 StarShips +{:.1f}% \u2022 Luck +{:.1f}%", expP, ssP, luckP).c_str());
		if(stClanDetailExpInfo) {
			std::wstring expTxt = (lvl >= 50) ? L"M\u00C1X" : epro::format(L"{} / {} ({:.1f}%)", expActual, expSiguiente, pctNivel);
			stClanDetailExpInfo->setText(epro::format(L"EXP Clan: {} \u2022 M\u00EDn. Nv: {} \u2022 Duelos Clan: {} ({}V/{}D \u2022 {:.1f}% WR)", expTxt, minLvl, duelosClan, victoriasClan, derrotasClan, winRateClan).c_str());
		}

		if(btnClanDetailLeave) btnClanDetailLeave->setVisible(myClanId == clanId);
		if(btnClanDetailRequest) {
			btnClanDetailRequest->setVisible(myClanId != clanId);
			btnClanDetailRequest->setEnabled(myClanId == 0);
		}

		if(resp.contains("solicitudes") && resp["solicitudes"].is_array() && myClanIsLeader) {
			for(const auto& s : resp["solicitudes"]) {
				ClanRequestItem rq;
				rq.id = SafeJsonInt(s, "Id", 0);
				rq.usuarioId = SafeJsonInt(s, "UsuarioId", 0);
				rq.usuario = BufferIO::DecodeUTF8(SafeJsonStr(s, "Usuario", ""));
				rq.nivel = SafeJsonInt(s, "Nivel", 1);
				rq.fechaSolicitud = BufferIO::DecodeUTF8(SafeJsonStr(s, "FechaSolicitud", ""));
				clanRequests.push_back(rq);
			}
		}

		if(pnlClanRequestsTable) {
			pnlClanRequestsTable->setVisible(myClanIsLeader);
			if(stClanNoRequests) stClanNoRequests->setVisible(clanRequests.empty());
			for(int i = 0; i < 4; ++i) {
				if(i < (int)clanRequests.size()) {
					const auto& rq = clanRequests[i];
					if(stClanReqUser[i]) {
						stClanReqUser[i]->setText(epro::format(L"{} (Nv. {})", rq.usuario, rq.nivel).c_str());
						stClanReqUser[i]->setVisible(true);
					}
					if(btnClanReqAccept[i]) btnClanReqAccept[i]->setVisible(true);
					if(btnClanReqReject[i]) btnClanReqReject[i]->setVisible(true);
				} else {
					if(stClanReqUser[i]) stClanReqUser[i]->setVisible(false);
					if(btnClanReqAccept[i]) btnClanReqAccept[i]->setVisible(false);
					if(btnClanReqReject[i]) btnClanReqReject[i]->setVisible(false);
				}
			}
		}

		if(resp.contains("miembros") && resp["miembros"].is_array()) {
			for(const auto& m : resp["miembros"]) {
				ClanMemberItem mb;
				mb.usuarioId = SafeJsonInt(m, "UsuarioId", 0);
				mb.usuario = BufferIO::DecodeUTF8(SafeJsonStr(m, "Usuario", ""));
				mb.rol = BufferIO::DecodeUTF8(SafeJsonStr(m, "RolClan", "Miembro"));
				mb.nivel = SafeJsonInt(m, "Nivel", 1);
				mb.expAportada = m.value("ExperienciaAportada", 0LL);
				mb.fechaIngreso = BufferIO::DecodeUTF8(SafeJsonStr(m, "FechaIngreso", ""));
				clanMembers.push_back(mb);
			}
		}
	}

	clanMemberPage = 0;
	RefreshClanMembersPage();
	ResizeEconomyScreens();
	wClanDetail->setVisible(true);
}

void Game::RefreshClanMembersPage() {
	int total = (int)clanMembers.size();
	int totalPages = std::max(1, (total + 5) / 6);
	if(clanMemberPage >= totalPages) clanMemberPage = totalPages - 1;
	if(clanMemberPage < 0) clanMemberPage = 0;

	if(stClanMemTotal) stClanMemTotal->setText(epro::format(L"Total: {} miembro(s)", total).c_str());
	if(stClanMemPage) stClanMemPage->setText(epro::format(L"P\u00E1gina {} de {}", clanMemberPage + 1, totalPages).c_str());
	if(btnClanMemPrev) btnClanMemPrev->setEnabled(clanMemberPage > 0);
	if(btnClanMemNext) btnClanMemNext->setEnabled(clanMemberPage + 1 < totalPages);

	int startIdx = clanMemberPage * 6;
	for(int r = 0; r < 6; ++r) {
		int idx = startIdx + r;
		if(idx < total) {
			const auto& mb = clanMembers[idx];
			if(stClanMemUser[r]) {
				stClanMemUser[r]->setText(mb.usuario.c_str());
				stClanMemUser[r]->setVisible(true);
			}
			if(stClanMemRole[r]) {
				stClanMemRole[r]->setText(mb.rol.c_str());
				stClanMemRole[r]->setVisible(true);
			}
			if(stClanMemLevel[r]) {
				stClanMemLevel[r]->setText(epro::format(L"Nv. {}", mb.nivel).c_str());
				stClanMemLevel[r]->setVisible(true);
			}
			if(stClanMemExp[r]) {
				stClanMemExp[r]->setText(epro::format(L"{} EXP", mb.expAportada).c_str());
				stClanMemExp[r]->setVisible(true);
			}
			if(stClanMemDate[r]) {
				stClanMemDate[r]->setText(mb.fechaIngreso.substr(0, 10).c_str());
				stClanMemDate[r]->setVisible(true);
			}
			if(btnClanMemKick[r]) {
				bool canKick = myClanIsLeader && (myClanId == currentViewingClanId) && (mb.rol != L"LIDER" && mb.rol != L"L\u00CDDER");
				btnClanMemKick[r]->setVisible(canKick);
				btnClanMemKick[r]->setEnabled(canKick);
			}
		} else {
			if(stClanMemUser[r]) stClanMemUser[r]->setVisible(false);
			if(stClanMemRole[r]) stClanMemRole[r]->setVisible(false);
			if(stClanMemLevel[r]) stClanMemLevel[r]->setVisible(false);
			if(stClanMemExp[r]) stClanMemExp[r]->setVisible(false);
			if(stClanMemDate[r]) stClanMemDate[r]->setVisible(false);
			if(btnClanMemKick[r]) btnClanMemKick[r]->setVisible(false);
		}
	}
}

void Game::RequestJoinClanId(int clanId) {
	if(clanId <= 0) return;
	nlohmann::json body;
	body["clanId"] = clanId;
	auto resp = CallSessionApi("/api/clans/request", sessionToken, body.dump());
	PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
	OpenClansMenu(ebClanSearch ? ebClanSearch->getText() : L"");
}

void Game::RespondClanRequestId(int reqId, bool accept) {
	if(reqId <= 0) return;
	nlohmann::json body;
	body["solicitudId"] = reqId;
	body["aceptar"] = accept;
	auto resp = CallSessionApi("/api/clans/respond", sessionToken, body.dump());
	PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
	if(currentViewingClanId > 0) OpenClanDetail(currentViewingClanId);
}

void Game::KickClanMember(int targetUserId) {
	if(targetUserId <= 0 || currentViewingClanId <= 0) return;
	nlohmann::json body;
	body["clanId"] = currentViewingClanId;
	body["miembroId"] = targetUserId;
	auto resp = CallSessionApi("/api/clans/kick", sessionToken, body.dump());
	PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
	OpenClanDetail(currentViewingClanId);
}

void Game::RequestLeaveMyClan() {
	if(myClanId <= 0) return;
	pendingConfirmType = 10;
	pendingConfirmId = myClanId;
	stConfirmPurchaseTitle->setText(L"SALIR DEL CLAN");
	stConfirmPurchaseMsg->setText(L"\u00BFEst\u00E1s seguro de salir de tu clan actual?");
	wConfirmPurchase->setVisible(true);
	env->getRootGUIElement()->bringToFront(wConfirmPurchase);
}

void Game::SubmitCreateClan() {
	std::string nom = ebClanCreateName ? BufferIO::EncodeUTF8(ebClanCreateName->getText()) : "";
	std::string desc = ebClanCreateDesc ? BufferIO::EncodeUTF8(ebClanCreateDesc->getText()) : "";
	int minLvl = 1;
	if(ebClanCreateMinLvl) {
		try { minLvl = std::stoi(BufferIO::EncodeUTF8(ebClanCreateMinLvl->getText())); } catch(...) { minLvl = 1; }
	}
	nlohmann::json body;
	body["nombre"] = nom;
	body["descripcion"] = desc;
	body["nivelMinimo"] = std::max(1, std::min(300, minLvl));
	auto resp = CallSessionApi("/api/clans/create", sessionToken, body.dump());
	if(pnlClanCreate) pnlClanCreate->setVisible(false);
	PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, resp.value("success", false) ? "mensaje" : "error", "Procesado.")));
	OpenClansMenu();
}

void Game::OpenMailbox(int returnTo) {
	mailboxReturnTarget = returnTo;
	if(mTopMenu) mTopMenu->setVisible(false);
	if(wBtnSettings) wBtnSettings->setVisible(false);
	HideAllEcosystemScreens();

	try {
		auto resp = CallSessionApi("/api/mailbox", sessionToken);
		mailboxItems.clear();
		if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
			if(resp.contains("items") && resp["items"].is_array()) {
				for(const auto& x : resp["items"]) {
					MailboxEntry it;
					it.id = SafeJsonInt64(x, "id", 0);
					it.tipoItem = SafeJsonStr(x, "tipoItem", "");
					it.referenciaId = SafeJsonInt(x, "referenciaId", 0);
					it.titulo = BufferIO::DecodeUTF8(SafeJsonStr(x, "titulo", ""));
					it.descripcion = BufferIO::DecodeUTF8(SafeJsonStr(x, "descripcion", ""));
					it.origen = BufferIO::DecodeUTF8(SafeJsonStr(x, "origen", "TIENDA"));
					it.estado = SafeJsonStr(x, "estado", "PENDIENTE");
					std::string fStr = SafeJsonStr(x, "fechaCreacion", "");
					if(!fStr.empty() && fStr.length() >= 10) {
						std::string y = fStr.substr(0, 4);
						std::string m = fStr.substr(5, 2);
						std::string d = fStr.substr(8, 2);
						it.fecha = BufferIO::DecodeUTF8(d + "/" + m + "/" + y);
					} else {
						it.fecha = L"—";
					}
					mailboxItems.push_back(it);
				}
			}
		}
	} catch(...) {}
	mailboxPage = 0;
	RefreshMailboxPage();
	ResizeEconomyScreens();
	wMailbox->setVisible(true);
}

void Game::RefreshMailboxPage() {
	int total = (int)mailboxItems.size();
	int totalPages = std::max(1, (total + MAILBOX_PAGE_SIZE - 1) / MAILBOX_PAGE_SIZE);
	if(mailboxPage >= totalPages) mailboxPage = totalPages - 1;
	if(mailboxPage < 0) mailboxPage = 0;

	if(stMbInfo) stMbInfo->setText(epro::format(L"Total: {} registro(s)", total).c_str());
	if(stMbPage) stMbPage->setText(epro::format(L"P\u00E1gina {} de {}", mailboxPage + 1, totalPages).c_str());
	if(btnMbPrev) btnMbPrev->setEnabled(mailboxPage > 0);
	if(btnMbNext) btnMbNext->setEnabled(mailboxPage + 1 < totalPages);

	for(int r = 0; r < 8; ++r) {
		int itemIdx = mailboxPage * MAILBOX_PAGE_SIZE + r;
		if(itemIdx < total) {
			const auto& it = mailboxItems[itemIdx];
			if(pnlMbRow[r]) pnlMbRow[r]->setVisible(true);
			bool pend = (it.estado == "PENDIENTE");
			if(stMbRowStatus[r]) {
				stMbRowStatus[r]->setText(BufferIO::DecodeUTF8(it.estado).c_str());
				stMbRowStatus[r]->setOverrideColor(pend ? irr::video::SColor(255, 251, 191, 36) : irr::video::SColor(255, 52, 211, 153));
			}
			if(stMbRowItem[r]) stMbRowItem[r]->setText(it.titulo.c_str());
			if(stMbRowDetail[r]) stMbRowDetail[r]->setText(it.descripcion.c_str());
			if(stMbRowOrigin[r]) stMbRowOrigin[r]->setText(it.origen.c_str());
			if(stMbRowDate[r]) stMbRowDate[r]->setText(it.fecha.c_str());

			if(pend) {
				if(stMbRowProcessed[r]) stMbRowProcessed[r]->setVisible(false);
				if(btnMbRowClaim[r]) {
					btnMbRowClaim[r]->setText((it.tipoItem == "POTENCIADOR" || it.tipoItem == "POTENCIADOR_CUSTOM") ? L"Reclamar y Potenciar" : L"Reclamar");
					btnMbRowClaim[r]->setVisible(true);
				}
				if(btnMbRowDiscard[r]) btnMbRowDiscard[r]->setVisible(true);
			} else {
				if(btnMbRowClaim[r]) btnMbRowClaim[r]->setVisible(false);
				if(btnMbRowDiscard[r]) btnMbRowDiscard[r]->setVisible(false);
				if(stMbRowProcessed[r]) stMbRowProcessed[r]->setVisible(true);
			}
		} else {
			if(pnlMbRow[r]) pnlMbRow[r]->setVisible(false);
		}
	}
}

void Game::ResolveMailboxRow(int r, bool claim) {
	try {
		int itemIdx = mailboxPage * MAILBOX_PAGE_SIZE + r;
		if(itemIdx < 0 || itemIdx >= (int)mailboxItems.size()) return;
		nlohmann::json body;
		body["buzonId"] = mailboxItems[itemIdx].id;
		body["accion"] = claim ? "RECLAMAR" : "DESCARTAR";
		auto resp = CallSessionApi("/api/mailbox/resolve", sessionToken, body.dump());
		if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
			std::wstring msg = BufferIO::DecodeUTF8(SafeJsonStr(resp, "mensaje", "Procesado."));
			OpenMailbox(mailboxReturnTarget);
			if(claim && resp.contains("cartas") && resp["cartas"].is_array() && !resp["cartas"].empty()) {
				FetchUserInventoryAndDecks();
				for(int i = 0; i < 3; ++i) {
					packRevealPendingArt[i] = 0;
					if(imgPackRevealArts[i]) imgPackRevealArts[i]->setVisible(false);
					if(stPackRevealNames[i]) stPackRevealNames[i]->setVisible(false);
				}
				std::string sn = SafeJsonStr(resp, "sobreNombre", "");
				size_t totalCartas = resp["cartas"].size();
				if(stPackRevealTitle) {
					if(!sn.empty())
						stPackRevealTitle->setText(epro::format(L"\u00A1SOBRE ABIERTO! \u2014 {} ({} cartas)", BufferIO::DecodeUTF8(sn), (int)totalCartas).c_str());
					else
						stPackRevealTitle->setText(L"\u00A1CARTA OBTENIDA!");
				}
				int idx = 0;
				for(const auto& pc : resp["cartas"]) {
					if(idx >= 3) break;
					uint32_t code = (uint32_t)SafeJsonInt(pc, "passcode", 0);
					packRevealPendingArt[idx] = code;
					if(imgPackRevealArts[idx]) {
						imgPackRevealArts[idx]->setImage(code > 0 ? imageManager.GetTextureCard(code, ART, false, true) : imageManager.tCover[0]);
						imgPackRevealArts[idx]->setVisible(true);
					}
					if(stPackRevealNames[idx]) {
						stPackRevealNames[idx]->setText(epro::format(L"{}\n[{}]",
							BufferIO::DecodeUTF8(SafeJsonStr(pc, "nombre", "")),
							BufferIO::DecodeUTF8(SafeJsonStr(pc, "rareza", ""))).c_str());
						stPackRevealNames[idx]->setVisible(true);
					}
					idx++;
				}
				ResizeEconomyScreens();
				if(wPackRevealOverlay) {
					wPackRevealOverlay->setVisible(true);
					if(env && env->getRootGUIElement()) env->getRootGUIElement()->bringToFront(wPackRevealOverlay);
				}
			} else {
				PopupMessage(msg);
			}
		} else {
			PopupMessage(BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "No se pudo procesar el elemento.")));
		}
	} catch(...) {
		PopupMessage(L"Error al procesar el elemento del Buz\u00F3n.");
	}
}

void Game::PopulateTabSettingsWindow() {
	//tab
	infosExpanded = 0;
	wInfos = AlignElementWithParent(irr::gui::CGUICustomTabControl::addCustomTabControl(env, Scale(1, 275, 301, 639), 0, false, false));
	wInfos->setVisible(false);
	//info
	{
		irr::gui::IGUITab* tabInfo = wInfos->addTab(gDataManager->GetSysString(1270).data());
		defaultStrings.emplace_back(tabInfo, 1270);
		{
			auto name = irr::gui::CGUICustomText::addCustomText(L"", false, env, tabInfo, -1, Scale(10, 10, 287, 32));
			name->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			name->setTextAutoScrolling(irr::gui::CGUICustomText::LEFT_TO_RIGHT_BOUNCING, 0, 1.0f, 0, 120, 300);
			stName = name;
		}
		stInfo = irr::gui::CGUICustomText::addCustomText(L"", false, env, tabInfo, -1, Scale(15, 37, 287, 60));
		stInfo->setWordWrap(true);
		stInfo->setOverrideColor(skin::CARDINFO_TYPES_COLOR_VAL);
		stDataInfo = irr::gui::CGUICustomText::addCustomText(L"", false, env, tabInfo, -1, Scale(15, 60, 287, 83));
		stDataInfo->setWordWrap(true);
		stDataInfo->setOverrideColor(skin::CARDINFO_STATS_COLOR_VAL);
		stSetName = irr::gui::CGUICustomText::addCustomText(L"", false, env, tabInfo, -1, Scale(15, 83, 287, 106));
		stSetName->setWordWrap(true);
		stSetName->setOverrideColor(skin::CARDINFO_ARCHETYPE_TEXT_COLOR_VAL);
		stSetName->setVisible(!gGameConfig->chkHideSetname);
		stPasscodeScope = irr::gui::CGUICustomText::addCustomText(L"", false, env, tabInfo, -1, Scale(15, 106, 287, 129));
		stPasscodeScope->setWordWrap(true);
		stPasscodeScope->setOverrideColor(skin::CARDINFO_PASSCODE_SCOPE_TEXT_COLOR_VAL);
		stPasscodeScope->setVisible(!gGameConfig->hidePasscodeScope);
		{
			auto text = irr::gui::CGUICustomText::addCustomText(L"", false, env, tabInfo, -1, Scale(15, 129, 287, 324));
			text->enableScrollBar();
			stText = text;
		}
		stText->setWordWrap(true);
		if(cardInfoFont) {
			stName->setOverrideFont(cardInfoFont);
			stInfo->setOverrideFont(cardInfoFont);
			stDataInfo->setOverrideFont(cardInfoFont);
			stSetName->setOverrideFont(cardInfoFont);
			stPasscodeScope->setOverrideFont(cardInfoFont);
			stText->setOverrideFont(cardInfoFont);
		}
	}
	//log
	{
		tabLog = wInfos->addTab(gDataManager->GetSysString(1271).data());
		defaultStrings.emplace_back(tabLog, 1271);
		lstLog = env->addListBox(Scale(10, 10, 290, 290), tabLog, LISTBOX_LOG, false);
		lstLog->setItemHeight(Scale(18));
		btnClearLog = env->addButton(Scale(160, 300, 260, 325), tabLog, BUTTON_CLEAR_LOG, gDataManager->GetSysString(1272).data());
		defaultStrings.emplace_back(btnClearLog, 1272);
		ApplyDuelBtnStyle(btnClearLog);
		btnExpandLog = env->addButton(Scale(40, 300, 140, 325), tabLog, BUTTON_EXPAND_INFOBOX, gDataManager->GetSysString(2043).data());
		defaultStrings.emplace_back(btnExpandLog, 2043);
		ApplyDuelBtnStyle(btnExpandLog);
	}
	//chat
	{
		tabChat = wInfos->addTab(gDataManager->GetSysString(1279).data());
		defaultStrings.emplace_back(tabChat, 1279);
		lstChat = env->addListBox(Scale(10, 10, 290, 290), tabChat, -1, false);
		lstChat->setItemHeight(Scale(18));
		btnClearChat = env->addButton(Scale(160, 300, 260, 325), tabChat, BUTTON_CLEAR_CHAT, gDataManager->GetSysString(1282).data());
		defaultStrings.emplace_back(btnClearChat, 1282);
		ApplyDuelBtnStyle(btnClearChat);
		btnExpandChat = env->addButton(Scale(40, 300, 140, 325), tabChat, BUTTON_EXPAND_INFOBOX, gDataManager->GetSysString(2043).data());
		defaultStrings.emplace_back(btnExpandChat, 2043);
		ApplyDuelBtnStyle(btnExpandChat);
	}
	//system
	{
		irr::s32 cur_y = 20;
		constexpr auto y_incr = 30;
		auto GetNextRect = [&cur_y, y_incr, this] {
			auto cur = cur_y;
			cur_y += y_incr;
			return Scale<irr::s32>(20, cur, 280, cur + 25);
		};
		auto GetCurrentRectWithXOffset = [&cur_y, this](irr::s32 x1, irr::s32 x2, bool is_scrollbar = false) {
			return Scale<irr::s32>(x1, cur_y + (is_scrollbar * 5), x2, cur_y + 25 - (is_scrollbar * 5));
		};
		irr::gui::IGUITab* _tabSystem = wInfos->addTab(gDataManager->GetSysString(1273).data());
		defaultStrings.emplace_back(_tabSystem, 1273);
		tabSystem = irr::gui::Panel::addPanel(env, _tabSystem, -1, { {}, _tabSystem->getAbsolutePosition().getSize() }, true, false);
		auto tabPanel = tabSystem->getSubpanel();
		tabSettings.chkIgnoreOpponents = env->addCheckBox(gGameConfig->chkIgnore1, GetNextRect(), tabPanel, CHECKBOX_IGNORE_OPPONENTS, gDataManager->GetSysString(1290).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkIgnoreOpponents);
		defaultStrings.emplace_back(tabSettings.chkIgnoreOpponents, 1290);
		tabSettings.chkIgnoreSpectators = env->addCheckBox(gGameConfig->chkIgnore2, GetNextRect(), tabPanel, CHECKBOX_IGNORE_SPECTATORS, gDataManager->GetSysString(1291).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkIgnoreSpectators);
		defaultStrings.emplace_back(tabSettings.chkIgnoreSpectators, 1291);
		tabSettings.chkQuickAnimation = env->addCheckBox(gGameConfig->quick_animation, GetNextRect(), tabPanel, CHECKBOX_QUICK_ANIMATION, gDataManager->GetSysString(1299).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkQuickAnimation);
		defaultStrings.emplace_back(tabSettings.chkQuickAnimation, 1299);
		tabSettings.chkTopdown = env->addCheckBox(gGameConfig->topdown_view, GetNextRect(), tabPanel, CHECKBOX_TOPDOWN, gDataManager->GetSysString(2093).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkTopdown);
		defaultStrings.emplace_back(tabSettings.chkTopdown, 2093);
		tabSettings.chkKeepFieldRatio = env->addCheckBox(gGameConfig->keep_aspect_ratio, GetNextRect(), tabPanel, CHECKBOX_KEEP_FIELD_ASPECT_RATIO, gDataManager->GetSysString(2094).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkKeepFieldRatio);
		defaultStrings.emplace_back(tabSettings.chkKeepFieldRatio, 2094);
		tabSettings.chkAlternativePhaseLayout = env->addCheckBox(gGameConfig->alternative_phase_layout, GetNextRect(), tabPanel, CHECKBOX_ALTERNATIVE_PHASE_LAYOUT, gDataManager->GetSysString(1298).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkAlternativePhaseLayout);
		defaultStrings.emplace_back(tabSettings.chkAlternativePhaseLayout, 1298);
		tabSettings.chkHideChainButtons = env->addCheckBox(gGameConfig->chkHideHintButton, GetNextRect(), tabPanel, CHECKBOX_CHAIN_BUTTONS, gDataManager->GetSysString(1355).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkHideChainButtons);
		defaultStrings.emplace_back(tabSettings.chkHideChainButtons, 1355);
		tabSettings.chkAutoChainOrder = env->addCheckBox(gGameConfig->chkAutoChain, GetNextRect(), tabPanel, CHECKBOX_AUTO_CHAIN_ORDER, gDataManager->GetSysString(1276).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkAutoChainOrder);
		defaultStrings.emplace_back(tabSettings.chkAutoChainOrder, 1276);
		// audio
		{
			const auto next_rect = GetNextRect();
			tabSettings.stNoAudioBackend = env->addStaticText(gDataManager->GetSysString(2058).data(), next_rect, false, true, tabPanel);
			defaultStrings.emplace_back(tabSettings.stNoAudioBackend, 2058);
			tabSettings.stNoAudioBackend->setVisible(false);
			tabSettings.chkEnableSound = env->addCheckBox(gGameConfig->enablesound, next_rect, tabPanel, CHECKBOX_ENABLE_SOUND, gDataManager->GetSysString(2047).data());
			menuHandler.MakeElementSynchronized(tabSettings.chkEnableSound);
			defaultStrings.emplace_back(tabSettings.chkEnableSound, 2047);
		}
		{
			tabSettings.stSoundVolume = env->addStaticText(gDataManager->GetSysString(2049).data(), GetCurrentRectWithXOffset(20, 80), false, true, tabPanel);
			defaultStrings.emplace_back(tabSettings.stSoundVolume, 2049);
			tabSettings.scrSoundVolume = env->addScrollBar(true, GetCurrentRectWithXOffset(85, 280, true), tabPanel, SCROLL_SOUND_VOLUME);
			menuHandler.MakeElementSynchronized(tabSettings.scrSoundVolume);
			tabSettings.scrSoundVolume->setMax(100);
			tabSettings.scrSoundVolume->setMin(0);
			tabSettings.scrSoundVolume->setPos(gGameConfig->soundVolume);
			tabSettings.scrSoundVolume->setLargeStep(1);
			tabSettings.scrSoundVolume->setSmallStep(1);
			cur_y += y_incr;
		}
		tabSettings.chkEnableMusic = env->addCheckBox(gGameConfig->enablemusic, GetNextRect(), tabPanel, CHECKBOX_ENABLE_MUSIC, gDataManager->GetSysString(2046).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkEnableMusic);
		defaultStrings.emplace_back(tabSettings.chkEnableMusic, 2046);
		{
			tabSettings.stMusicVolume = env->addStaticText(gDataManager->GetSysString(2048).data(), GetCurrentRectWithXOffset(20, 80), false, true, tabPanel);
			defaultStrings.emplace_back(tabSettings.stMusicVolume, 2048);
			tabSettings.scrMusicVolume = env->addScrollBar(true, GetCurrentRectWithXOffset(85, 280, true), tabPanel, SCROLL_MUSIC_VOLUME);
			menuHandler.MakeElementSynchronized(tabSettings.scrMusicVolume);
			tabSettings.scrMusicVolume->setMax(100);
			tabSettings.scrMusicVolume->setMin(0);
			tabSettings.scrMusicVolume->setPos(gGameConfig->musicVolume);
			tabSettings.scrMusicVolume->setLargeStep(1);
			tabSettings.scrMusicVolume->setSmallStep(1);
			cur_y += y_incr;
		}
		tabSettings.chkNoChainDelay = env->addCheckBox(gGameConfig->chkWaitChain, irr::core::recti(0, 0, 0, 0), tabPanel, CHECKBOX_NO_CHAIN_DELAY, gDataManager->GetSysString(1277).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkNoChainDelay);
		defaultStrings.emplace_back(tabSettings.chkNoChainDelay, 1277);
		tabSettings.chkNoChainDelay->setVisible(false);
		tabSettings.chkIgnoreDeckContents = env->addCheckBox(gGameConfig->ignoreDeckContents, irr::core::recti(0, 0, 0, 0), tabPanel, CHECKBOX_IGNORE_DECK_CONTENTS, gDataManager->GetSysString(12119).data());
		menuHandler.MakeElementSynchronized(tabSettings.chkIgnoreDeckContents);
		defaultStrings.emplace_back(tabSettings.chkIgnoreDeckContents, 12119);
		tabSettings.chkIgnoreDeckContents->setVisible(false);
		// Check OnResize for button placement information
		cur_y += 5;
		btnTabShowSettings = env->addButton(GetNextRect(), tabPanel, BUTTON_SHOW_SETTINGS, gDataManager->GetSysString(2059).data());
		defaultStrings.emplace_back(btnTabShowSettings, 2059);
		ApplyDuelBtnStyle(btnTabShowSettings);
		btnTabShowSettings->setOverrideColor(irr::video::SColor(255, 56, 189, 248));
		/* padding = */ env->addStaticText(L"", Scale(20, cur_y, 280, cur_y + 10), false, true, tabPanel, -1, false);
	}
	//repositories (oculta del tab bar)
	{
		tabRepositories = env->addTab(Scale(0, 0, 1, 1), wInfos, -1);
		tabRepositories->setVisible(false);
		tabRepositories->setEnabled(false);
		mTabRepositories = irr::gui::CGUICustomContextMenu::addCustomContextMenu(env, tabRepositories, -1, Scale(1, 275, 301, 639));
		mTabRepositories->setCloseHandling(irr::gui::ECONTEXT_MENU_CLOSE::ECMC_HIDE);
	}
}

void Game::PopulateSettingsWindow() {
	gSettings.tabcontrolwindow = irr::gui::CGUIWindowedTabControl::addCGUIWindowedTabControl(env, Scale(180, 85, 840, 515), gDataManager->GetSysString(1273).data());

	gSettings.window = gSettings.tabcontrolwindow->getWindow();
	defaultStrings.emplace_back(gSettings.window, 1273);
	gSettings.window->setVisible(false);

	irr::s32 cur_y = 5;
	irr::s32 cur_x = 15;
	constexpr auto y_incr = 30;
	constexpr auto x_incr = 325;
	auto ResetXandY = [&cur_y, base_y = cur_y, &cur_x, base_x = cur_x] {
		cur_y = base_y;
		cur_x = base_x;
	};
	auto IncrementXorY = [&cur_y, y_incr, &cur_x, x_incr] {
		if(cur_x > x_incr) {
			cur_x -= x_incr;
			cur_y += y_incr;
		} else
			cur_x += x_incr;
	};
	auto GetNextRect = [&cur_y, &cur_x, &IncrementXorY, this] {
		auto cury = cur_y;
		auto curx = cur_x;
		IncrementXorY();
		return Scale<irr::s32>(curx, cury, curx + 305, cury + 25);
	};
	auto GetCurrentRectWithXOffset = [&cur_y, &cur_x, this](irr::s32 x1, irr::s32 x2, bool is_scrollbar_text = false) {
		const auto x_incr = cur_x - 15;
		return Scale<irr::s32>(x1 + x_incr, cur_y, x2 + x_incr, cur_y + 25 - (is_scrollbar_text * 5));
	};
	{
		gSettings.client.construct(env, gSettings.tabcontrolwindow, gDataManager->GetSysString(2088).data());
		defaultStrings.emplace_back(gSettings.client.tab, 2088);

		auto* sPanel = gSettings.client.panel->getSubpanel();
		gSettings.chkShowScopeLabel = env->addCheckBox(gGameConfig->showScopeLabel, Scale(0, 0, 10, 10), sPanel, CHECKBOX_SHOW_SCOPE_LABEL, gDataManager->GetSysString(2076).data());
		gSettings.chkShowScopeLabel->setVisible(false);
		defaultStrings.emplace_back(gSettings.chkShowScopeLabel, 2076);
		gSettings.chkShowFPS = env->addCheckBox(gGameConfig->showFPS, GetNextRect(), sPanel, CHECKBOX_SHOW_FPS, gDataManager->GetSysString(1445).data());
		defaultStrings.emplace_back(gSettings.chkShowFPS, 1445);
		gSettings.chkHideSetname = env->addCheckBox(gGameConfig->chkHideSetname, Scale(0, 0, 10, 10), sPanel, CHECKBOX_HIDE_ARCHETYPES, gDataManager->GetSysString(1354).data());
		defaultStrings.emplace_back(gSettings.chkHideSetname, 1354);
		gSettings.chkHidePasscodeScope = env->addCheckBox(gGameConfig->hidePasscodeScope, Scale(0, 0, 10, 10), sPanel, CHECKBOX_HIDE_PASSCODE_SCOPE, gDataManager->GetSysString(2063).data());
		defaultStrings.emplace_back(gSettings.chkHidePasscodeScope, 2063);
		gSettings.chkFilterBot = env->addCheckBox(gGameConfig->filterBot, Scale(0, 0, 10, 10), sPanel, CHECKBOX_FILTER_BOT, gDataManager->GetSysString(2069).data());
		defaultStrings.emplace_back(gSettings.chkFilterBot, 2069);
		{
			gSettings.stCurrentSkin = env->addStaticText(gDataManager->GetSysString(2064).data(), Scale(0, 0, 10, 10), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stCurrentSkin, 2064);
			gSettings.cbCurrentSkin = AddComboBox(env, Scale(0, 0, 10, 10), sPanel, COMBOBOX_CURRENT_SKIN);
			ReloadCBCurrentSkin();
			gSettings.stCurrentSkin->setVisible(false);
			gSettings.cbCurrentSkin->setVisible(false);
		}
		{
			gSettings.stCurrentLocale = env->addStaticText(gDataManager->GetSysString(2067).data(), GetCurrentRectWithXOffset(15, 90), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stCurrentLocale, 2067);
			PopulateLocales();
			gSettings.cbCurrentLocale = AddComboBox(env, GetCurrentRectWithXOffset(95, 320), sPanel, COMBOBOX_CURRENT_LOCALE);
			auto selectedLocale = gSettings.cbCurrentLocale->addItem(L"English");
			for(const auto& _locale : locales) {
				auto& locale = _locale.first;
				auto itemIndex = gSettings.cbCurrentLocale->addItem(Utils::ToUnicodeIfNeeded(locale).data());
				if(gGameConfig->locale == locale) {
					selectedLocale = itemIndex;
				}
			}
			gSettings.cbCurrentLocale->setSelected(selectedLocale);
			IncrementXorY();
		}
		gSettings.btnReloadSkin = env->addButton(Scale(0, 0, 10, 10), sPanel, BUTTON_RELOAD_SKIN, gDataManager->GetSysString(2066).data());
		defaultStrings.emplace_back(gSettings.btnReloadSkin, 2066);
		{
			gSettings.stDpiScale = env->addStaticText(gDataManager->GetSysString(2070).data(), GetCurrentRectWithXOffset(15, 90), false, false, sPanel);
			defaultStrings.emplace_back(gSettings.stDpiScale, 2070);
			gSettings.ebDpiScale = env->addEditBox(WStr(gGameConfig->dpi_scale * 100), GetCurrentRectWithXOffset(95, 150), true, sPanel, EDITBOX_NUMERIC);
			env->addStaticText(L"%", GetCurrentRectWithXOffset(155, 170), false, false, sPanel);
			gSettings.ebDpiScale->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
			gSettings.btnRestart = env->addButton(GetCurrentRectWithXOffset(175, 320), sPanel, BUTTON_APPLY_RESTART, gDataManager->GetSysString(2071).data());
			defaultStrings.emplace_back(gSettings.btnRestart, 2071);
			IncrementXorY();
		}
#ifdef UPDATE_URL
		gSettings.chkUpdates = env->addCheckBox(gGameConfig->noClientUpdates, Scale(0, 0, 10, 10), sPanel, -1, gDataManager->GetSysString(1466).data());
		defaultStrings.emplace_back(gSettings.chkUpdates, 1466);
		if(gSettings.chkUpdates) gSettings.chkUpdates->setVisible(false);
#endif
		gSettings.chkHideHandsInReplays = env->addCheckBox(gGameConfig->hideHandsInReplays, Scale(0, 0, 10, 10), sPanel, CHECKBOX_HIDE_HANDS_REPLAY, gDataManager->GetSysString(2080).data());
		defaultStrings.emplace_back(gSettings.chkHideHandsInReplays, 2080);
		gSettings.chkConfirmDeckClear = env->addCheckBox(gGameConfig->confirm_clear_deck, Scale(0, 0, 10, 10), sPanel, CHECKBOX_CONFIRM_DECK_CLEAR, gDataManager->GetSysString(12104).data());
		defaultStrings.emplace_back(gSettings.chkConfirmDeckClear, 12104);
		gSettings.chkIgnoreDeckContents = env->addCheckBox(gGameConfig->ignoreDeckContents, Scale(0, 0, 10, 10), sPanel, CHECKBOX_IGNORE_DECK_CONTENTS, gDataManager->GetSysString(12119).data());
		menuHandler.MakeElementSynchronized(gSettings.chkIgnoreDeckContents);
		defaultStrings.emplace_back(gSettings.chkIgnoreDeckContents, 12119);
		gSettings.chkAddCardNamesInDeckList = env->addCheckBox(gGameConfig->addCardNamesToDeckList, Scale(0, 0, 10, 10), sPanel, CHECKBOX_ADD_CARD_NAME_TO_DECK_LIST, gDataManager->GetSysString(12123).data());
		defaultStrings.emplace_back(gSettings.chkAddCardNamesInDeckList, 12123);
	}

	{
		gSettings.system.construct(env, gSettings.tabcontrolwindow, gDataManager->GetSysString(2089).data());
		defaultStrings.emplace_back(gSettings.system.tab, 2089);

		ResetXandY();
		auto* sPanel = gSettings.system.panel->getSubpanel();
		gSettings.chkIgnoreOpponents = env->addCheckBox(gGameConfig->chkIgnore1, GetNextRect(), sPanel, CHECKBOX_IGNORE_OPPONENTS, gDataManager->GetSysString(1290).data());
		menuHandler.MakeElementSynchronized(gSettings.chkIgnoreOpponents);
		defaultStrings.emplace_back(gSettings.chkIgnoreOpponents, 1290);
		gSettings.chkIgnoreSpectators = env->addCheckBox(gGameConfig->chkIgnore2, GetNextRect(), sPanel, CHECKBOX_IGNORE_SPECTATORS, gDataManager->GetSysString(1291).data());
		menuHandler.MakeElementSynchronized(gSettings.chkIgnoreSpectators);
		defaultStrings.emplace_back(gSettings.chkIgnoreSpectators, 1291);
		gSettings.chkQuickAnimation = env->addCheckBox(gGameConfig->quick_animation, GetNextRect(), sPanel, CHECKBOX_QUICK_ANIMATION, gDataManager->GetSysString(1299).data());
		menuHandler.MakeElementSynchronized(gSettings.chkQuickAnimation);
		defaultStrings.emplace_back(gSettings.chkQuickAnimation, 1299);

		gSettings.chkTopdown = env->addCheckBox(gGameConfig->topdown_view, GetNextRect(), sPanel, CHECKBOX_TOPDOWN, gDataManager->GetSysString(2093).data());
		menuHandler.MakeElementSynchronized(gSettings.chkTopdown);
		defaultStrings.emplace_back(gSettings.chkTopdown, 2093);
		gSettings.chkKeepFieldRatio = env->addCheckBox(gGameConfig->keep_aspect_ratio, GetNextRect(), sPanel, CHECKBOX_KEEP_FIELD_ASPECT_RATIO, gDataManager->GetSysString(2094).data());
		menuHandler.MakeElementSynchronized(gSettings.chkKeepFieldRatio);
		defaultStrings.emplace_back(gSettings.chkKeepFieldRatio, 2094);
		gSettings.chkKeepCardRatio = env->addCheckBox(gGameConfig->keep_cardinfo_aspect_ratio, GetNextRect(), sPanel, CHECKBOX_KEEP_CARD_ASPECT_RATIO, gDataManager->GetSysString(2095).data());
		defaultStrings.emplace_back(gSettings.chkKeepCardRatio, 2095);

		gSettings.chkAlternativePhaseLayout = env->addCheckBox(gGameConfig->alternative_phase_layout, GetNextRect(), sPanel, CHECKBOX_ALTERNATIVE_PHASE_LAYOUT, gDataManager->GetSysString(1298).data());
		menuHandler.MakeElementSynchronized(gSettings.chkAlternativePhaseLayout);
		defaultStrings.emplace_back(gSettings.chkAlternativePhaseLayout, 1298);
		gSettings.chkHideChainButtons = env->addCheckBox(gGameConfig->chkHideHintButton, GetNextRect(), sPanel, CHECKBOX_CHAIN_BUTTONS, gDataManager->GetSysString(1355).data());
		menuHandler.MakeElementSynchronized(gSettings.chkHideChainButtons);
		defaultStrings.emplace_back(gSettings.chkHideChainButtons, 1355);
		gSettings.chkAutoChainOrder = env->addCheckBox(gGameConfig->chkAutoChain, GetNextRect(), sPanel, CHECKBOX_AUTO_CHAIN_ORDER, gDataManager->GetSysString(1276).data());
		menuHandler.MakeElementSynchronized(gSettings.chkAutoChainOrder);
		defaultStrings.emplace_back(gSettings.chkAutoChainOrder, 1276);
		gSettings.chkDottedLines = env->addCheckBox(gGameConfig->dotted_lines, GetNextRect(), sPanel, CHECKBOX_DOTTED_LINES, gDataManager->GetSysString(1376).data());
		defaultStrings.emplace_back(gSettings.chkDottedLines, 1376);
#if (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
		{
			const auto type = driver->getDriverType();
			if(type == irr::video::EDT_OGLES1 || type == irr::video::EDT_OGLES2) {
				gSettings.chkDottedLines->setEnabled(false);
				gSettings.chkDottedLines->setChecked(false);
				gGameConfig->dotted_lines = false;
			}
		}
#endif
		gSettings.chkMAutoPos = env->addCheckBox(gGameConfig->chkMAutoPos, GetNextRect(), sPanel, -1, gDataManager->GetSysString(1274).data());
		defaultStrings.emplace_back(gSettings.chkMAutoPos, 1274);
		gSettings.chkSTAutoPos = env->addCheckBox(gGameConfig->chkSTAutoPos, GetNextRect(), sPanel, -1, gDataManager->GetSysString(1278).data());
		defaultStrings.emplace_back(gSettings.chkSTAutoPos, 1278);
		{
			gSettings.chkRandomPos = env->addCheckBox(gGameConfig->chkRandomPos, GetCurrentRectWithXOffset(35, 320), sPanel, -1, gDataManager->GetSysString(1275).data());
			defaultStrings.emplace_back(gSettings.chkRandomPos, 1275);
			IncrementXorY();
		}
		gSettings.chkNoChainDelay = env->addCheckBox(gGameConfig->chkWaitChain, GetNextRect(), sPanel, CHECKBOX_NO_CHAIN_DELAY, gDataManager->GetSysString(1277).data());
		menuHandler.MakeElementSynchronized(gSettings.chkNoChainDelay);
		defaultStrings.emplace_back(gSettings.chkNoChainDelay, 1277);

		gSettings.chkAutoRPS = env->addCheckBox(gGameConfig->chkAutoRPS, GetNextRect(), sPanel, CHECKBOX_AUTO_RPS, gDataManager->GetSysString(12124).data());
		defaultStrings.emplace_back(gSettings.chkAutoRPS, 12124);
	}

	{
		gSettings.sound.construct(env, gSettings.tabcontrolwindow, gDataManager->GetSysString(2090).data());
		defaultStrings.emplace_back(gSettings.sound.tab, 2090);

		ResetXandY();
		auto* sPanel = gSettings.sound.panel->getSubpanel();

		if constexpr(SoundManager::HasMultipleBackends()) {
			gSettings.stAudioBackend = env->addStaticText(gDataManager->GetSysString(12125).data(), GetCurrentRectWithXOffset(15, 115), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stAudioBackend, 12125);
			gSettings.cbAudioBackend = AddComboBox(env, GetCurrentRectWithXOffset(120, 320), sPanel, -1);
			int selected_backend = 0;
			for(const auto& backend : SoundManager::GetSupportedBackends()) {
				if(auto idx = gSettings.cbAudioBackend->addItem(epro::to_wstring(backend).data(), backend); backend == gGameConfig->sound_backend) {
					selected_backend = idx;
				}
			}
			gSettings.cbAudioBackend->setSelected(selected_backend);
			cur_y += y_incr;
		}

		gSettings.chkEnableSound = env->addCheckBox(gGameConfig->enablesound, GetNextRect(), sPanel, CHECKBOX_ENABLE_SOUND, gDataManager->GetSysString(2047).data());
		menuHandler.MakeElementSynchronized(gSettings.chkEnableSound);
		defaultStrings.emplace_back(gSettings.chkEnableSound, 2047);
		{
			gSettings.stSoundVolume = env->addStaticText(gDataManager->GetSysString(2049).data(), GetCurrentRectWithXOffset(15, 75), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stSoundVolume, 2049);
			gSettings.scrSoundVolume = env->addScrollBar(true, GetCurrentRectWithXOffset(80, 320, true), sPanel, SCROLL_SOUND_VOLUME);
			menuHandler.MakeElementSynchronized(gSettings.scrSoundVolume);
			gSettings.scrSoundVolume->setMax(100);
			gSettings.scrSoundVolume->setMin(0);
			gSettings.scrSoundVolume->setPos(gGameConfig->soundVolume);
			gSettings.scrSoundVolume->setLargeStep(1);
			gSettings.scrSoundVolume->setSmallStep(1);
			IncrementXorY();
		}
		gSettings.chkEnableMusic = env->addCheckBox(gGameConfig->enablemusic, GetNextRect(), sPanel, CHECKBOX_ENABLE_MUSIC, gDataManager->GetSysString(2046).data());
		menuHandler.MakeElementSynchronized(gSettings.chkEnableMusic);
		defaultStrings.emplace_back(gSettings.chkEnableMusic, 2046);
		{
			gSettings.stMusicVolume = env->addStaticText(gDataManager->GetSysString(2048).data(), GetCurrentRectWithXOffset(15, 75), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stMusicVolume, 2048);
			gSettings.scrMusicVolume = env->addScrollBar(true, GetCurrentRectWithXOffset(80, 320, true), sPanel, SCROLL_MUSIC_VOLUME);
			menuHandler.MakeElementSynchronized(gSettings.scrMusicVolume);
			gSettings.scrMusicVolume->setMax(100);
			gSettings.scrMusicVolume->setMin(0);
			gSettings.scrMusicVolume->setPos(gGameConfig->musicVolume);
			gSettings.scrMusicVolume->setLargeStep(1);
			gSettings.scrMusicVolume->setSmallStep(1);
			IncrementXorY();
		}
		gSettings.chkLoopMusic = env->addCheckBox(gGameConfig->loopMusic, GetNextRect(), sPanel, CHECKBOX_LOOP_MUSIC, gDataManager->GetSysString(2079).data());
		defaultStrings.emplace_back(gSettings.chkLoopMusic, 2079);
		gSettings.stNoAudioBackend = env->addStaticText(gDataManager->GetSysString(2058).data(), GetCurrentRectWithXOffset(15, 320), false, true, sPanel);
		defaultStrings.emplace_back(gSettings.stNoAudioBackend, 2058);
		gSettings.stNoAudioBackend->setVisible(false);
	}

	{
		gSettings.graphics.construct(env, gSettings.tabcontrolwindow, gDataManager->GetSysString(2091).data());
		defaultStrings.emplace_back(gSettings.graphics.tab, 2091);

		ResetXandY();
		auto* sPanel = gSettings.graphics.panel->getSubpanel();
		gSettings.chkScaleBackground = env->addCheckBox(gGameConfig->scale_background, GetNextRect(), sPanel, CHECKBOX_SCALE_BACKGROUND, gDataManager->GetSysString(2061).data());
		defaultStrings.emplace_back(gSettings.chkScaleBackground, 2061);
		gSettings.chkAccurateBackgroundResize = env->addCheckBox(gGameConfig->accurate_bg_resize, GetNextRect(), sPanel, CHECKBOX_ACCURATE_BACKGROUND_RESIZE, gDataManager->GetSysString(2062).data());
		defaultStrings.emplace_back(gSettings.chkAccurateBackgroundResize, 2062);
		gSettings.chkDrawFieldSpells = env->addCheckBox(gGameConfig->draw_field_spell, GetNextRect(), sPanel, CHECKBOX_DRAW_FIELD_SPELLS, gDataManager->GetSysString(2068).data());
		defaultStrings.emplace_back(gSettings.chkDrawFieldSpells, 2068);
		{
			gSettings.stAntiAlias = env->addStaticText(gDataManager->GetSysString(2075).data(), GetCurrentRectWithXOffset(15, 220), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stAntiAlias, 2075);
			gSettings.ebAntiAlias = env->addEditBox(WStr(gGameConfig->antialias), GetCurrentRectWithXOffset(225, 320), true, sPanel, EDITBOX_NUMERIC);
			IncrementXorY();
		}
		{
			gSettings.stVSync = env->addStaticText(gDataManager->GetSysString(2073).data(), GetCurrentRectWithXOffset(15, 105), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stVSync, 2073);
			gSettings.cbVSync = AddComboBox(env, GetCurrentRectWithXOffset(110, 320), sPanel, COMBOBOX_VSYNC);
			ReloadCBVsync();
			gSettings.cbVSync->setSelected(gGameConfig->vsync);
			IncrementXorY();
		}
		{
			gSettings.stFPSCap = env->addStaticText(gDataManager->GetSysString(2074).data(), GetCurrentRectWithXOffset(15, 220), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stFPSCap, 2074);
			gSettings.ebFPSCap = env->addEditBox(WStr(gGameConfig->maxFPS), GetCurrentRectWithXOffset(225, 275), true, sPanel, EDITBOX_FPS_CAP);
			gSettings.btnFPSCap = env->addButton(GetCurrentRectWithXOffset(280, 320), sPanel, BUTTON_FPS_CAP, gDataManager->GetSysString(1211).data());
			defaultStrings.emplace_back(gSettings.btnFPSCap, 1211);
			IncrementXorY();
		}
		{
			gSettings.stVideoDriver = env->addStaticText(gDataManager->GetSysString(2096).data(), GetCurrentRectWithXOffset(15, 105), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stVideoDriver, 2096);
			gSettings.cbVideoDriver = AddComboBox(env, GetCurrentRectWithXOffset(110, 320), sPanel, -1);
			int selected_driver = 0;
			for(const auto& cur_driver : supported_graphic_drivers) {
				const auto idx = gSettings.cbVideoDriver->addItem(cur_driver.first.data(), cur_driver.second);
				if(cur_driver.second == gGameConfig->driver_type)
					selected_driver = idx;
			}
			gSettings.cbVideoDriver->setSelected(selected_driver);
			IncrementXorY();
		}
	}

	{
		gSettings.system.construct(env, gSettings.tabcontrolwindow, gDataManager->GetSysString(2092).data());
		defaultStrings.emplace_back(gSettings.system.tab, 2092);

		ResetXandY();
		auto* sPanel = gSettings.system.panel->getSubpanel();
		gSettings.chkFullscreen = env->addCheckBox(gGameConfig->fullscreen, Scale(0, 0, 10, 10), sPanel, CHECKBOX_FULLSCREEN, gDataManager->GetSysString(2060).data());
		defaultStrings.emplace_back(gSettings.chkFullscreen, 2060);
#if EDOPRO_ANDROID || EDOPRO_IOS
		gSettings.chkFullscreen->setChecked(true);
		gSettings.chkFullscreen->setEnabled(false);
#elif EDOPRO_MACOS
		gSettings.chkFullscreen->setEnabled(false);
#endif
		gSettings.chkShowConsole = env->addCheckBox(gGameConfig->showConsole, Scale(0, 0, 10, 10), sPanel, -1, gDataManager->GetSysString(2072).data());
		defaultStrings.emplace_back(gSettings.chkShowConsole, 2072);
#if !EDOPRO_WINDOWS
		gSettings.chkShowConsole->setChecked(false);
		gSettings.chkShowConsole->setEnabled(false);
#endif
		{
			gSettings.stCoreLogOutput = env->addStaticText(gDataManager->GetSysString(1998).data(), Scale(0, 0, 10, 10), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stCoreLogOutput, 1998);
			gSettings.cbCoreLogOutput = AddComboBox(env, Scale(0, 0, 10, 10), sPanel, COMBOBOX_CORE_LOG_OUTPUT);
			ReloadCBCoreLogOutput();
			gSettings.stCoreLogOutput->setVisible(false);
			gSettings.cbCoreLogOutput->setVisible(false);
		}
		{
			gSettings.stMaxImagesPerFrame = env->addStaticText(gDataManager->GetSysString(2097).data(), GetCurrentRectWithXOffset(15, 270), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stMaxImagesPerFrame, 2097);
			gSettings.ebMaxImagesPerFrame = env->addEditBox(WStr(gGameConfig->maxImagesPerFrame), GetCurrentRectWithXOffset(275, 320), true, sPanel, EDITBOX_NUMERIC);
			IncrementXorY();
		}
		{
			gSettings.stImageLoadThreads = env->addStaticText(gDataManager->GetSysString(2098).data(), Scale(0, 0, 10, 10), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stImageLoadThreads, 2098);
			gSettings.ebImageLoadThreads = env->addEditBox(WStr(gGameConfig->imageLoadThreads), Scale(0, 0, 10, 10), true, sPanel, EDITBOX_NUMERIC);
			gSettings.stImageLoadThreads->setVisible(false);
			gSettings.ebImageLoadThreads->setVisible(false);
		}
		{
			gSettings.stImageDownloadThreads = env->addStaticText(gDataManager->GetSysString(2099).data(), GetCurrentRectWithXOffset(15, 270), false, true, sPanel);
			defaultStrings.emplace_back(gSettings.stImageDownloadThreads, 2099);
			gSettings.ebImageDownloadThreads = env->addEditBox(WStr(gGameConfig->imageDownloadThreads), GetCurrentRectWithXOffset(275, 320), true, sPanel, EDITBOX_NUMERIC);
			IncrementXorY();
		}
#ifdef DISCORD_APP_ID
		gSettings.chkDiscordIntegration = env->addCheckBox(gGameConfig->discordIntegration, Scale(0, 0, 10, 10), sPanel, CHECKBOX_DISCORD_INTEGRATION, gDataManager->GetSysString(2078).data());
		defaultStrings.emplace_back(gSettings.chkDiscordIntegration, 2078);
		gSettings.chkDiscordIntegration->setEnabled(discord.IsInitialized());
		if(gSettings.chkDiscordIntegration) gSettings.chkDiscordIntegration->setVisible(false);
#endif
		gSettings.chkLogDownloadErrors = env->addCheckBox(gGameConfig->logDownloadErrors, Scale(0, 0, 10, 10), sPanel, CHECKBOX_LOG_DOWNLOAD_ERRORS, gDataManager->GetSysString(12100).data());
		defaultStrings.emplace_back(gSettings.chkLogDownloadErrors, 12100);
		if(gSettings.chkHideSetname) gSettings.chkHideSetname->setVisible(false);
		if(gSettings.chkHidePasscodeScope) gSettings.chkHidePasscodeScope->setVisible(false);
		if(gSettings.chkFilterBot) gSettings.chkFilterBot->setVisible(false);
		if(gSettings.btnReloadSkin) gSettings.btnReloadSkin->setVisible(false);
		if(gSettings.chkHideHandsInReplays) gSettings.chkHideHandsInReplays->setVisible(false);
		if(gSettings.chkConfirmDeckClear) gSettings.chkConfirmDeckClear->setVisible(false);
		if(gSettings.chkIgnoreDeckContents) gSettings.chkIgnoreDeckContents->setVisible(false);
		if(gSettings.chkAddCardNamesInDeckList) gSettings.chkAddCardNamesInDeckList->setVisible(false);
		if(gSettings.chkFullscreen) gSettings.chkFullscreen->setVisible(false);
		if(gSettings.chkShowConsole) gSettings.chkShowConsole->setVisible(false);
		if(gSettings.chkLogDownloadErrors) gSettings.chkLogDownloadErrors->setVisible(false);
#if EDOPRO_MACOS && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
		gSettings.chkIntegratedGPU = env->addCheckBox(gGameConfig->useIntegratedGpu, GetNextRect(), sPanel, -1, gDataManager->GetSysString(12101).data());
		defaultStrings.emplace_back(gSettings.chkIntegratedGPU, 12101);
#endif
#if EDOPRO_ANDROID
		gSettings.chkNativeKeyboard = env->addCheckBox(gGameConfig->native_keyboard, GetNextRect(), sPanel, CHECKBOX_NATIVE_KEYBOARD, gDataManager->GetSysString(12102).data());
		defaultStrings.emplace_back(gSettings.chkNativeKeyboard, 12102);
		gSettings.chkNativeMouse = env->addCheckBox(gGameConfig->native_mouse, GetNextRect(), sPanel, CHECKBOX_NATIVE_MOUSE, gDataManager->GetSysString(12103).data());
		defaultStrings.emplace_back(gSettings.chkNativeMouse, 12103);
#endif
	}
}
#undef WStr
static inline irr::core::matrix4 BuildProjectionMatrix(irr::f32 left, irr::f32 right, irr::f32 ratio = 1.f) {
	irr::core::matrix4 mProjection;
	mProjection.buildProjectionMatrixPerspectiveLH((right - left) * ratio, CAMERA_TOP - CAMERA_BOTTOM, 1.0f, 100.0f);
	mProjection[8] = (CAMERA_LEFT + CAMERA_RIGHT) / (CAMERA_LEFT - CAMERA_RIGHT);
	mProjection[9] = (CAMERA_TOP + CAMERA_BOTTOM) / (CAMERA_BOTTOM - CAMERA_TOP);
	return mProjection;
}

irr::core::vector3df getTarget() {
	return { FIELD_X, 0.f, 0.f };
}
irr::core::vector3df getPosition() {
	if(gGameConfig->topdown_view)
		return { FIELD_X, 0.f, FIELD_Z * 1.4f };
	return { FIELD_X, FIELD_Y, FIELD_Z };
}
irr::core::vector3df getUpVector() {
	if(gGameConfig->topdown_view)
		return { 0.f, -1.f, 0.f };
	return { 0.f, 0.f, 1.f };
}

static const auto defaultProjection = BuildProjectionMatrix(CAMERA_LEFT, CAMERA_RIGHT);

#ifdef _WIN32
#ifndef LLMHF_INJECTED
#define LLMHF_INJECTED 0x00000001
#endif
#ifndef LLMHF_LOWER_IL_INJECTED
#define LLMHF_LOWER_IL_INJECTED 0x00000002
#endif
#ifndef LLKHF_INJECTED
#define LLKHF_INJECTED 0x00000010
#endif
#ifndef LLKHF_LOWER_IL_INJECTED
#define LLKHF_LOWER_IL_INJECTED 0x00000002
#endif
#ifndef VK_PACKET
#define VK_PACKET 0xE7
#endif

static HHOOK s_aniMouseHook = nullptr;
static HHOOK s_aniKeyHook = nullptr;
static WNDPROC s_aniOrigWndProc = nullptr;
static HWND s_aniGameHwnd = nullptr;
static DWORD s_aniSelfPid = 0;
static std::atomic<bool> s_aniBlockSyntheticInput{ true };
static std::atomic<bool> s_aniEditBoxFocused{ false };
static std::atomic<uint64_t> s_aniLastRealMouseDownMs{ 0 };
static std::atomic<int> s_aniBlockedMouseCount{ 0 };
static std::atomic<int> s_aniBlockedBgClickCount{ 0 };
static std::atomic<int> s_aniBlockedKeyCount{ 0 };
static std::atomic<int> s_aniSamePxStreak{ 0 };
static std::atomic<int> s_aniMaxSamePxStreak{ 0 };
static std::atomic<long> s_aniLastClickX{ -99999 };
static std::atomic<long> s_aniLastClickY{ -99999 };

static bool AniIsOurWindow(HWND h) {
	if(!h) return false;
	DWORD pid = 0;
	GetWindowThreadProcessId(h, &pid);
	return pid != 0 && pid == s_aniSelfPid;
}

static LRESULT CALLBACK AniLowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
	if(nCode == HC_ACTION && lParam != 0) {
		const bool isBtnDown = (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN || wParam == WM_LBUTTONDBLCLK || wParam == WM_RBUTTONDBLCLK);
		const bool isBtnUp = (wParam == WM_LBUTTONUP || wParam == WM_RBUTTONUP || wParam == WM_MBUTTONUP);
		if(isBtnDown || isBtnUp) {
			const MSLLHOOKSTRUCT* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
			HWND target = WindowFromPoint(ms->pt);
			if(AniIsOurWindow(target)) {
				const bool isRealTouchOrPen = ((static_cast<uint64_t>(ms->dwExtraInfo) & 0xFFFFFF00ULL) == 0xFF515700ULL);
				const bool isInjected = ((ms->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) != 0);
				if(isInjected && !isRealTouchOrPen) {
					if(isBtnDown) s_aniBlockedMouseCount.fetch_add(1, std::memory_order_relaxed);
					if(s_aniBlockSyntheticInput.load(std::memory_order_relaxed)) {
						return 1;
					}
				} else if(isBtnDown) {
					s_aniLastRealMouseDownMs.store(GetTickCount64(), std::memory_order_relaxed);
					if(wParam == WM_LBUTTONDOWN) {
						long lx = s_aniLastClickX.exchange(ms->pt.x, std::memory_order_relaxed);
						long ly = s_aniLastClickY.exchange(ms->pt.y, std::memory_order_relaxed);
						if(lx == ms->pt.x && ly == ms->pt.y) {
							int st = s_aniSamePxStreak.fetch_add(1, std::memory_order_relaxed) + 1;
							int mx = s_aniMaxSamePxStreak.load(std::memory_order_relaxed);
							if(st > mx) s_aniMaxSamePxStreak.store(st, std::memory_order_relaxed);
						} else {
							s_aniSamePxStreak.store(1, std::memory_order_relaxed);
						}
					}
				}
			}
		}
	}
	return CallNextHookEx(s_aniMouseHook, nCode, wParam, lParam);
}

static LRESULT CALLBACK AniLowLevelKeyProc(int nCode, WPARAM wParam, LPARAM lParam) {
	if(nCode == HC_ACTION && lParam != 0 && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
		if(AniIsOurWindow(GetForegroundWindow())) {
			const KBDLLHOOKSTRUCT* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
			const bool isInjected = ((kb->flags & (LLKHF_INJECTED | LLKHF_LOWER_IL_INJECTED)) != 0);
			// Permitir siempre teclados físicos (cableados/inalámbricos) y escritura normal en EditBox (IME/teclado táctil)
			if(isInjected && !s_aniEditBoxFocused.load(std::memory_order_relaxed) && kb->vkCode != VK_PACKET) {
				s_aniBlockedKeyCount.fetch_add(1, std::memory_order_relaxed);
				if(s_aniBlockSyntheticInput.load(std::memory_order_relaxed)) {
					return 1; // Bloquea pulsaciones sintéticas fuera de campos de texto
				}
			}
		}
	}
	return CallNextHookEx(s_aniKeyHook, nCode, wParam, lParam);
}

static LRESULT CALLBACK AniGameWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	if(msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
		const bool isTouchMsg = ((static_cast<uint64_t>(GetMessageExtraInfo()) & 0xFFFFFF00ULL) == 0xFF515700ULL);
		const uint64_t nowMs = GetTickCount64();
		const uint64_t lastReal = s_aniLastRealMouseDownMs.load(std::memory_order_relaxed);
		const uint64_t ageMs = (nowMs >= lastReal) ? (nowMs - lastReal) : 0ULL;
		// Si llega WM_LBUTTONDOWN directo por PostMessage/SendMessage sin pasar por periférico físico ni touch real
		if(!isTouchMsg && s_aniMouseHook != nullptr && ageMs > 500ULL) {
			s_aniBlockedBgClickCount.fetch_add(1, std::memory_order_relaxed);
			if(s_aniBlockSyntheticInput.load(std::memory_order_relaxed)) {
				return 0;
			}
		}
	}
	return CallWindowProcW(s_aniOrigWndProc, hWnd, msg, wParam, lParam);
}

static void AniInstallInputShield(irr::video::IVideoDriver* drv) {
	s_aniSelfPid = GetCurrentProcessId();
	s_aniLastRealMouseDownMs.store(GetTickCount64(), std::memory_order_relaxed);
	HMODULE hMod = GetModuleHandleW(nullptr);
	if(!s_aniMouseHook) {
		s_aniMouseHook = SetWindowsHookExW(WH_MOUSE_LL, AniLowLevelMouseProc, hMod, 0);
	}
	if(!s_aniKeyHook) {
		s_aniKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, AniLowLevelKeyProc, hMod, 0);
	}
	if(!s_aniOrigWndProc && drv) {
		auto vd = drv->getExposedVideoData();
		HWND h = reinterpret_cast<HWND>(vd.OpenGLWin32.HWnd);
		if(!h) h = reinterpret_cast<HWND>(vd.D3D9.HWnd);
		if(!h) h = GetActiveWindow();
		if(h && AniIsOurWindow(h)) {
			s_aniGameHwnd = h;
			s_aniOrigWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(AniGameWndProc)));
		}
	}
}

static void AniRemoveInputShield() {
	if(s_aniGameHwnd && s_aniOrigWndProc) {
		SetWindowLongPtrW(s_aniGameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(s_aniOrigWndProc));
		s_aniOrigWndProc = nullptr;
		s_aniGameHwnd = nullptr;
	}
	if(s_aniMouseHook) {
		UnhookWindowsHookEx(s_aniMouseHook);
		s_aniMouseHook = nullptr;
	}
	if(s_aniKeyHook) {
		UnhookWindowsHookEx(s_aniKeyHook);
		s_aniKeyHook = nullptr;
	}
}
#endif

static epro::mutex s_dynBannerMutex;
static std::vector<std::string> s_dynBannerPaths;
static std::string s_dynAvatarFramePath;
static std::string s_dynBannerFramePath;
static irr::video::ITexture* s_texLobbyBannerFrame = nullptr;
static std::atomic<bool> s_dynBannerDirty{ false };
static std::atomic<bool> s_dynBannerSyncing{ false };

static void SyncLobbyBannersAsync(const std::string& token) {
	if(s_dynBannerSyncing.exchange(true)) return;
	epro::thread([token]() {
		try {
			auto resp = CallSessionApi("/api/lobby/banners", token, "");
			if(resp.contains("banners") && resp["banners"].is_array()) {
				Utils::MakeDirectory(EPRO_TEXT("textures"));
				Utils::MakeDirectory(EPRO_TEXT("textures/lobby_banners_cache"));
				std::vector<std::string> orderedPaths;
				std::set<std::string> keepNames;
				auto hosts = GetCandidateApiHosts();
				for(const auto& item : resp["banners"]) {
					if(!item.is_object()) continue;
					std::string name = SafeJsonStr(item, "name", "");
					std::string md5 = SafeJsonStr(item, "md5", "");
					std::string urlPath = SafeJsonStr(item, "url", "");
					if(name.empty() || urlPath.empty()) continue;
					std::string safeName;
					for(char ch : name) {
						if((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-')
							safeName.push_back(ch);
						else
							safeName.push_back('_');
					}
					std::string cacheFile = (md5.size() >= 8 ? md5.substr(0, 8) + "_" : "") + safeName;
					std::string localRel = "textures/lobby_banners_cache/" + cacheFile;
					keepNames.insert(cacheFile);
					if(!Utils::FileExists(Utils::ToPathString(localRel))) {
						for(const auto& h : hosts) {
							auto curl = curl_easy_init();
							if(!curl) continue;
							std::string fullUrl = h + urlPath;
							std::string bytes;
							curl_easy_setopt(curl, CURLOPT_URL, fullUrl.c_str());
							curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
							curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
							curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
							curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
							curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
							curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
							curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
							curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
							long code = 0;
							auto rc = curl_easy_perform(curl);
							curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
							curl_easy_cleanup(curl);
							if(rc == CURLE_OK && code == 200 && !bytes.empty()) {
								std::ofstream out(localRel, std::ios::binary);
								if(out) {
									out.write(bytes.data(), bytes.size());
									out.close();
									break;
								}
							}
						}
					}
					if(Utils::FileExists(Utils::ToPathString(localRel)))
						orderedPaths.push_back(localRel);
				}
				for(const auto& f : Utils::FindFiles(EPRO_TEXT("textures/lobby_banners_cache/"), { EPRO_TEXT("png"), EPRO_TEXT("jpg"), EPRO_TEXT("jpeg") })) {
					std::string fn = Utils::ToUTF8IfNeeded(f);
					if(keepNames.find(fn) == keepNames.end()) {
						std::string delPath = "textures/lobby_banners_cache/" + fn;
						std::remove(delPath.c_str());
					}
				}
				std::string newAvFrame, newBnFrame;
				if(resp.contains("frames") && resp["frames"].is_object()) {
					Utils::MakeDirectory(EPRO_TEXT("textures/lobby_frames_cache"));
					std::set<std::string> keepFrames;
					auto syncFrame = [&](const char* key, std::string& dst) {
						if(!resp["frames"].contains(key) || !resp["frames"][key].is_object()) return;
						const auto& fi = resp["frames"][key];
						std::string fnm = SafeJsonStr(fi, "name", "");
						std::string fmd = SafeJsonStr(fi, "md5", "");
						std::string furl = SafeJsonStr(fi, "url", "");
						if(fnm.empty() || furl.empty()) return;
						std::string sfn;
						for(char ch : fnm) sfn.push_back(((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='.'||ch=='_'||ch=='-') ? ch : '_');
						std::string cf = (fmd.size() >= 8 ? fmd.substr(0, 8) + "_" : "") + sfn;
						std::string rel = "textures/lobby_frames_cache/" + cf;
						keepFrames.insert(cf);
						if(!Utils::FileExists(Utils::ToPathString(rel))) {
							for(const auto& h : hosts) {
								auto curl = curl_easy_init();
								if(!curl) continue;
								std::string fullUrl = h + furl;
								std::string bytes;
								curl_easy_setopt(curl, CURLOPT_URL, fullUrl.c_str());
								curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
								curl_easy_setopt(curl, CURLOPT_TIMEOUT, 12L);
								curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
								curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
								curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NpcHttpCallback);
								curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bytes);
								curl_easy_setopt(curl, CURLOPT_USERAGENT, Utils::GetUserAgent().data());
								curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
								long code = 0;
								auto rc = curl_easy_perform(curl);
								curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
								curl_easy_cleanup(curl);
								if(rc == CURLE_OK && code == 200 && !bytes.empty()) {
									std::ofstream out(rel, std::ios::binary);
									if(out) { out.write(bytes.data(), bytes.size()); out.close(); break; }
								}
							}
						}
						if(Utils::FileExists(Utils::ToPathString(rel))) dst = rel;
					};
					syncFrame("avatar", newAvFrame);
					syncFrame("banner", newBnFrame);
					for(const auto& f : Utils::FindFiles(EPRO_TEXT("textures/lobby_frames_cache/"), { EPRO_TEXT("png"), EPRO_TEXT("jpg"), EPRO_TEXT("jpeg") })) {
						std::string fn = Utils::ToUTF8IfNeeded(f);
						if(keepFrames.find(fn) == keepFrames.end()) {
							std::string delPath = "textures/lobby_frames_cache/" + fn;
							std::remove(delPath.c_str());
						}
					}
				}
				{
					std::lock_guard<epro::mutex> lk(s_dynBannerMutex);
					if(orderedPaths != s_dynBannerPaths || newAvFrame != s_dynAvatarFramePath || newBnFrame != s_dynBannerFramePath) {
						s_dynBannerPaths = std::move(orderedPaths);
						s_dynAvatarFramePath = std::move(newAvFrame);
						s_dynBannerFramePath = std::move(newBnFrame);
						s_dynBannerDirty.store(true);
					}
				}
			}
		} catch(...) {}
		s_dynBannerSyncing.store(false);
	}).detach();
}

bool Game::MainLoop() {
	irr::core::matrix4 mProjection;
	camera = smgr->addCameraSceneNode(0);
	auto UpdateAspectRatio = [this]() {
		if(!gGameConfig->keep_aspect_ratio) {
			camera->setProjectionMatrix(defaultProjection);
			return;
		}
		const float ratio = ((float)window_size.Width / (float)window_size.Height);
		camera->setProjectionMatrix(BuildProjectionMatrix(CAMERA_BOTTOM, CAMERA_TOP, ratio));
	};
	auto UpdateCameraPosition = [this] {
		camera->setPosition(getPosition());
		camera->setUpVector(getUpVector());
		if(dInfo.isInDuel)
			dField.RefreshAllCards();
	};
	UpdateAspectRatio();

	current_topdown = gGameConfig->topdown_view;
	current_keep_aspect_ratio = gGameConfig->keep_aspect_ratio;

	camera->setTarget(irr::core::vector3df(FIELD_X, 0, 0));
	UpdateCameraPosition();

	smgr->setAmbientLight(irr::video::SColorf(1.0f, 1.0f, 1.0f));
	float atkframe = 0.1f;
#if EDOPRO_LINUX
	bool last_resize = false;
	irr::core::dimension2d<irr::u32> prev_window_size;
#endif
	const irr::ITimer* timer = device->getTimer();
	uint32_t cur_time = 0;
	uint32_t prev_time = timer->getRealTime();
	float frame_counter = 0.0f;
	int fps = 0;
	bool was_connected = false;
	bool update_prompted = false;
	bool update_checked = false;
	if(!driver->queryFeature(irr::video::EVDF_TEXTURE_NPOT)) {
		auto SetClamp = [](irr::video::SMaterialLayer layer[irr::video::MATERIAL_MAX_TEXTURES]) {
			layer[0].TextureWrapU = irr::video::ETC_CLAMP_TO_EDGE;
			layer[0].TextureWrapV = irr::video::ETC_CLAMP_TO_EDGE;
		};
		SetClamp(matManager.mCard.TextureLayer);
		SetClamp(matManager.mTexture.TextureLayer);
		SetClamp(matManager.mBackLine.TextureLayer);
		SetClamp(matManager.mSelField.TextureLayer);
		SetClamp(matManager.mLinkedField.TextureLayer);
		SetClamp(matManager.mMutualLinkedField.TextureLayer);
		SetClamp(matManager.mOutLine.TextureLayer);
		SetClamp(matManager.mTRTexture.TextureLayer);
		SetClamp(matManager.mATK.TextureLayer);
		SetClamp(matManager.mCard.TextureLayer);
	}
	if (gGameConfig->fullscreen) {
		bool currentlyFullscreen = false;
		GUIUtils::ToggleFullscreen(device, currentlyFullscreen);
	}
#ifdef _WIN32
	AniInstallInputShield(driver);
#endif
	while(!restart && device->run()) {
#ifdef _WIN32
		s_aniEditBoxFocused.store(env && env->getFocus() && env->getFocus()->getType() == irr::gui::EGUIET_EDIT_BOX, std::memory_order_relaxed);
#endif
		DispatchQueue();
		if(should_reload_skin) {
			should_reload_skin = false;
			if(Utils::ToPathString(gSettings.cbCurrentSkin->getItem(gSettings.cbCurrentSkin->getSelected())) != gGameConfig->skin) {
				gGameConfig->skin = Utils::ToPathString(gSettings.cbCurrentSkin->getItem(gSettings.cbCurrentSkin->getSelected()));
				ApplySkin(gGameConfig->skin);
			} else {
				ApplySkin(EPRO_TEXT(""), true);
			}
		}
		ParseGithubRepositories(gRepoManager->GetReadyRepos());
		if(ServerLobby::HasRefreshedRooms())
			ServerLobby::FillOnlineRooms();
#ifdef YGOPRO_BUILD_DLL
		if(!dInfo.isStarted) {
			LoadCoreFromRepos();
		}
#endif //YGOPRO_BUILD_DLL
		for(auto& repo : gRepoManager->GetRepoStatus()) {
			repoInfoGui[repo.first].progress1->setProgress(repo.second);
			repoInfoGui[repo.first].progress2->setProgress(repo.second);
		}
		gSoundManager->Tick();
		fps++;
		auto now = timer->getRealTime();
		delta_time = now - prev_time;
		prev_time = now;
		cur_time += delta_time;
		gJWrapper->ProcessEvents();
		ProcessPendingLoginResult();
		ProcessPendingLobbyStats();
		{
			static auto lastLobbyPoll = std::chrono::steady_clock::now();
			static bool wasMainMenuVisible = false;
			bool menuVis = (wMainMenu && wMainMenu->isVisible());
			auto now = std::chrono::steady_clock::now();
			if(menuVis && (!wasMainMenuVisible || std::chrono::duration_cast<std::chrono::seconds>(now - lastLobbyPoll).count() >= 15)) {
				lastLobbyPoll = now;
				FetchLobbyStatsAsync();
			std::thread([this]() { FetchUserInventoryAndDecks(); }).detach();
			}
			static auto lastBannerSync = std::chrono::steady_clock::now() - std::chrono::seconds(120);
			if(menuVis && (!wasMainMenuVisible || std::chrono::duration_cast<std::chrono::seconds>(now - lastBannerSync).count() >= 60)) {
				lastBannerSync = now;
				SyncLobbyBannersAsync(sessionToken);
			}
			if(s_dynBannerDirty.exchange(false)) {
				std::vector<std::string> paths;
				std::string avF, bnF;
				{
					std::lock_guard<epro::mutex> lk(s_dynBannerMutex);
					paths = s_dynBannerPaths;
					avF = s_dynAvatarFramePath;
					bnF = s_dynBannerFramePath;
				}
				std::vector<irr::video::ITexture*> nextTex;
				for(const auto& p : paths) {
					if(auto* t = driver->getTexture(p.c_str()))
						nextTex.push_back(t);
				}
				if(nextTex.empty()) {
					if(auto* t = driver->getTexture("textures/lobby_banner.png")) nextTex.push_back(t);
					else if(auto* t2 = driver->getTexture("textures/lobby_banner.jpg")) nextTex.push_back(t2);
				}
				lobbyBannerTextures = std::move(nextTex);
				lobbyBannerIndex = 0;
				if(!avF.empty() && imgLobbyAvatarBg) {
					if(auto* at = driver->getTexture(avF.c_str())) imgLobbyAvatarBg->setImage(at);
				}
				if(!bnF.empty()) {
					s_texLobbyBannerFrame = driver->getTexture(bnF.c_str());
				}
				SetLobbyBannerIndex(0);
				ResizeMainMenuScreen();
			}
			wasMainMenuVisible = menuVis;
			if(menuVis && lobbyBannerTextures.size() > 1 && std::chrono::duration_cast<std::chrono::seconds>(now - lastLobbyBannerSwitch).count() >= 7) {
				SetLobbyBannerIndex(lobbyBannerIndex + 1);
			}
			static auto lastHeartbeat = std::chrono::steady_clock::now();
			if(isLoggedIn && !sessionToken.empty() && std::chrono::duration_cast<std::chrono::seconds>(now - lastHeartbeat).count() >= 15) {
				lastHeartbeat = now;
				std::string hbTok = sessionToken;
				epro::thread([hbTok]() { CallSessionApi("/api/auth/heartbeat", hbTok, "{}"); }).detach();
			}
		}
		if(!dInfo.isInDuel && pendingDuelReward.valid) {
			ShowDuelRewardWindow();
			pendingDuelReward.valid = false;
		}
		if(!dInfo.isInDuel && wDuelReward && wDuelReward->isVisible()) {
			env->getRootGUIElement()->bringToFront(wDuelReward);
		}
		if(wStoreCards && wStoreCards->isVisible()) {
			for(int i = 0; i < 14; ++i) {
				if(storeCardPendingArt[i] > 0 && imgCardCardArts[i]) {
					auto cTex = imageManager.GetTextureCard(storeCardPendingArt[i], ART, false, true);
					if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) {
						imgCardCardArts[i]->setImage(cTex);
						storeCardPendingArt[i] = 0;
					}
				}
			}
		}
		if(wStorePacks && wStorePacks->isVisible()) {
			for(int i = 0; i < 12; ++i) {
				if(storePackPendingArt[i] > 0 && imgPackCardArts[i]) {
					auto cTex = imageManager.GetTextureCard(storePackPendingArt[i], ART, false, true);
					if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) {
						imgPackCardArts[i]->setImage(cTex);
						storePackPendingArt[i] = 0;
					}
				}
			}
		}
		if(wStorePacks && wStorePacks->isVisible() && wPackPoolOverlay && wPackPoolOverlay->isVisible()) {
			for(int i = 0; i < 12; ++i) {
				if(packPoolPendingArt[i] > 0 && imgPackPoolArts[i]) {
					auto cTex = imageManager.GetTextureCard(packPoolPendingArt[i], ART, false, true);
					if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) {
						imgPackPoolArts[i]->setImage(cTex);
						packPoolPendingArt[i] = 0;
					}
				}
			}
		}
		if(wPackRevealOverlay && wPackRevealOverlay->isVisible()) {
			for(int i = 0; i < 3; ++i) {
				if(packRevealPendingArt[i] > 0 && imgPackRevealArts[i]) {
					auto cTex = imageManager.GetTextureCard(packRevealPendingArt[i], ART, false, true);
					if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) {
						imgPackRevealArts[i]->setImage(cTex);
						packRevealPendingArt[i] = 0;
					}
				}
			}
		}
		if(wDuelReward && wDuelReward->isVisible() && activeDuelRewardCardCode > 0 && imgDuelRewardCard) {
			auto cTex = imageManager.GetTextureCard(activeDuelRewardCardCode, ART, false, true);
			if(cTex && cTex != imageManager.tCover[0] && cTex != imageManager.tUnknown) {
				imgDuelRewardCard->setImage(cTex);
				activeDuelRewardCardCode = 0;
			}
		}
		bool resized = false;
		auto size = driver->getScreenSize();
#if EDOPRO_LINUX
		prev_window_size = std::exchange(window_size, size);
		if(prev_window_size != window_size && !last_resize && prev_window_size.Width != 0 && prev_window_size.Height != 0) {
			last_resize = true;
		} else if((prev_window_size == window_size && last_resize) || (prev_window_size.Width == 0 && prev_window_size.Height == 0)) {
			last_resize = false;
#else
		if(window_size != size) {
#endif
			resized = true;
			window_size = size;
			window_scale.X = (window_size.Width / 1024.0) / gGameConfig->dpi_scale;
			window_scale.Y = (window_size.Height / 640.0) / gGameConfig->dpi_scale;
			cardimagetextureloading = false;
			UpdateAspectRatio();
			should_refresh_hands = true;
			OnResize();
		}
#ifdef YGOPRO_BUILD_DLL
		if(coreJustLoaded) {
			if(stMessage->getText() == gDataManager->GetSysString(1430))
				HideElement(wMessage);
			RefreshUICoreVersion();
			env->setFocus(stACMessage);
			stACMessage->setText(epro::format(gDataManager->GetSysString(1431), corename).data());
			PopupElement(wACMessage, 30);
			coreJustLoaded = false;
		}
#endif //YGOPRO_BUILD_DLL
		frame_counter += (float)delta_time * 60.0f/1000.0f;
		float remainder;
		frame_counter = std::modf(frame_counter, &remainder);
		delta_frames = std::round(remainder);
		for(uint32_t i = 0; i < delta_frames; i++){
			linePatternD3D = (linePatternD3D + 1) % 30;
			linePatternGL = (linePatternGL << 1) | (linePatternGL >> 15);
		}
		atkframe += 0.1f * (float)delta_time * 60.0f / 1000.0f;
		atkdy = (float)sin(atkframe);
		driver->beginScene(true, true, irr::video::SColor(0, 0, 0, 0));
		gMutex.lock();
		ProcessPendingHostPrepTextures();
		auto isEcosystemVisible = [&]() -> bool {
			return (wMainMenu && wMainMenu->isVisible()) || (wStoreMenu && wStoreMenu->isVisible()) ||
				(wStoreDonations && wStoreDonations->isVisible()) ||
				(wStoreAvatars && wStoreAvatars->isVisible()) || (wStoreBoosters && wStoreBoosters->isVisible()) ||
				(wStoreVip && wStoreVip->isVisible()) || (wStoreCards && wStoreCards->isVisible()) ||
				(wStorePacks && wStorePacks->isVisible()) || (wPlayerProfile && wPlayerProfile->isVisible()) ||
				(wProfileInfo && wProfileInfo->isVisible()) || (wProfileMedals && wProfileMedals->isVisible()) ||
				(wProfileAvatars && wProfileAvatars->isVisible()) || (wEventsHub && wEventsHub->isVisible()) ||
				(wEventsMenu && wEventsMenu->isVisible()) || (wOrbsEvent && wOrbsEvent->isVisible()) || (wAttendanceEvent && wAttendanceEvent->isVisible()) || (wClansMenu && wClansMenu->isVisible()) ||
				(wClanDetail && wClanDetail->isVisible()) ||
				(wMailbox && wMailbox->isVisible()) ||
				(wRankingMenu && wRankingMenu->isVisible()) ||
				(wReplay && wReplay->isVisible()) ||
				(wAdventureMode && wAdventureMode->isVisible()) ||
				(wRoomListPlaceholder && wRoomListPlaceholder->isVisible());
		};
		{
			bool shouldShowNav = !dInfo.isInDuel && !is_building && isEcosystemVisible();
			if(wTopNavBar && wTopNavBar->isVisible() != shouldShowNav)
				ShowTopNavBar(shouldShowNav);
		}
		if(dInfo.isInDuel) {
			if(dInfo.isReplay)
				discord.UpdatePresence(DiscordWrapper::REPLAY);
			else if(dInfo.isHandTest)
				discord.UpdatePresence(DiscordWrapper::HAND_TEST);
			else if(dInfo.isSingleMode)
				discord.UpdatePresence(DiscordWrapper::PUZZLE);
			else {
				if(dInfo.isStarted)
					discord.UpdatePresence(DiscordWrapper::DUEL_STARTED);
				else
					discord.UpdatePresence(DiscordWrapper::DUEL);
			}
			if (showcardcode == 1 || showcardcode == 3)
				gSoundManager->PlayBGM(SoundManager::BGM::WIN, gGameConfig->loopMusic);
			else if (showcardcode == 2)
				gSoundManager->PlayBGM(SoundManager::BGM::LOSE, gGameConfig->loopMusic);
			else if (dInfo.lp[0] > 0 && dInfo.lp[0] <= dInfo.lp[1] / 2)
				gSoundManager->PlayBGM(SoundManager::BGM::DISADVANTAGE, gGameConfig->loopMusic);
			else if (dInfo.lp[0] > 0 && dInfo.lp[0] >= dInfo.lp[1] * 2)
				gSoundManager->PlayBGM(SoundManager::BGM::ADVANTAGE, gGameConfig->loopMusic);
			else
				gSoundManager->PlayBGM(SoundManager::BGM::DUEL, gGameConfig->loopMusic);
			EnableMaterial2D(true);
			if(current_topdown)
				DrawBackImage(imageManager.tBackGround_duel_topdown, resized);
			else
				DrawBackImage(imageManager.tBackGround, resized);
			DrawBackGround();
			DrawCards();
			DrawMisc();
			smgr->drawAll();
			driver->setMaterial(irr::video::IdentityMaterial);
			ClearZBuffer(driver);//Without this, "animations" are drawn behind everything
			EnableMaterial2D(false);
		} else if(is_building) {
			if(is_siding)
				discord.UpdatePresence(DiscordWrapper::DECK_SIDING);
			else
				discord.UpdatePresence(DiscordWrapper::DECK);
			gSoundManager->PlayBGM(SoundManager::BGM::DECK, gGameConfig->loopMusic);
			DrawBackImage(imageManager.tBackGround_deck, resized);
			EnableMaterial2D(true);
			DrawDeckBd();
			EnableMaterial2D(false);
		} else {
			if(dInfo.isInLobby)
				discord.UpdatePresence(DiscordWrapper::IN_LOBBY);
			else
				discord.UpdatePresence(DiscordWrapper::MENU);
			gSoundManager->PlayBGM(SoundManager::BGM::MENU, gGameConfig->loopMusic);
			if((wHostPrepare && wHostPrepare->isVisible()) || (wLanWindow && wLanWindow->isVisible()) || (wCreateHost && wCreateHost->isVisible()) || (wRoomListPlaceholder && wRoomListPlaceholder->isVisible())) {
				static irr::video::ITexture* tRoomBg = nullptr;
				if(!tRoomBg && driver)
					tRoomBg = driver->getTexture("textures/bg_duel.jpg");
				DrawBackImage(tRoomBg ? tRoomBg : imageManager.tBackGround, resized);
			} else if(isEcosystemVisible()) {
				auto isProfileSectionVisible = [&]() -> bool {
					return (wPlayerProfile && wPlayerProfile->isVisible()) ||
						(wStoreMenu && wStoreMenu->isVisible()) ||
						(wStoreDonations && wStoreDonations->isVisible()) ||
						(wStoreAvatars && wStoreAvatars->isVisible()) ||
						(wStoreBoosters && wStoreBoosters->isVisible()) ||
						(wStoreVip && wStoreVip->isVisible()) ||
						(wStoreCards && wStoreCards->isVisible()) ||
						(wStorePacks && wStorePacks->isVisible()) ||
						(wProfileInfo && wProfileInfo->isVisible()) ||
						(wMailbox && wMailbox->isVisible()) ||
				(wRankingMenu && wRankingMenu->isVisible()) ||
						(wProfileMedals && wProfileMedals->isVisible()) ||
						(wProfileAvatars && wProfileAvatars->isVisible()) ||
						(wEventsHub && wEventsHub->isVisible()) ||
						(wEventsMenu && wEventsMenu->isVisible()) ||
						(wOrbsEvent && wOrbsEvent->isVisible()) || (wAttendanceEvent && wAttendanceEvent->isVisible()) ||
						(wClansMenu && wClansMenu->isVisible()) ||
						(wClanDetail && wClanDetail->isVisible()) ||
						(wReplay && wReplay->isVisible()) ||
						(wAdventureMode && wAdventureMode->isVisible());
				};
				static irr::video::ITexture* tLobbyCircuits = nullptr;
				if(!tLobbyCircuits && driver) tLobbyCircuits = driver->getTexture("textures/bg_lobby_circuits.jpg");
				if(wMainMenu && wMainMenu->isVisible() && tLobbyCircuits) {
					DrawBackImage(tLobbyCircuits, resized);
					if(wLobbyBannerPanel && wLobbyBannerPanel->isVisible()) {
						auto br = wLobbyBannerPanel->getAbsolutePosition();
						int ix = br.getWidth() * 45 / 1000;
						int iy = br.getHeight() * 65 / 1000;
						driver->draw2DRectangle(irr::video::SColor(215, 5, 9, 20),
							irr::core::recti(br.UpperLeftCorner.X + ix, br.UpperLeftCorner.Y + iy, br.LowerRightCorner.X - ix, br.LowerRightCorner.Y - iy));
					}
				} else if(isProfileSectionVisible() && tBgInterfaces) {
					DrawBackImage(tBgInterfaces, resized);
				} else {
					// Fondo degradado oscuro estilo web para Lobby, Perfil, Tienda, Buzon, Medallas, Eventos y Clanes
					const irr::core::recti fullRect(0, 0, (irr::s32)window_size.Width, (irr::s32)window_size.Height);
					driver->draw2DRectangle(
						fullRect,
						irr::video::SColor(255, 6, 9, 19),
						irr::video::SColor(255, 11, 22, 46),
						irr::video::SColor(255, 4, 7, 15),
						irr::video::SColor(255, 8, 14, 30)
					);
				}
			} else {
				DrawBackImage(imageManager.tBackGround_menu, resized);
			}
		}
		if(current_topdown != gGameConfig->topdown_view || current_keep_aspect_ratio != gGameConfig->keep_aspect_ratio) {
			if(std::exchange(gGameConfig->topdown_view, current_topdown) != gGameConfig->topdown_view)
				UpdateCameraPosition();
			if(std::exchange(gGameConfig->keep_aspect_ratio, current_keep_aspect_ratio) != gGameConfig->keep_aspect_ratio) {
				UpdateAspectRatio();
				ResizePhaseButtons();
				should_refresh_hands = true;
			}
		} else if(should_refresh_hands && dInfo.isInDuel) {
			should_refresh_hands = false;
			dField.RefreshHandHitboxes();
		}
#if !EDOPRO_ANDROID
		// text width is actual size, other pixels are relative to the assumed 1024x640
		// so we recompensate for the scale factor and window resizing
		int fpsCounterWidth = fpsCounter->getTextWidth() / (dpi_scale * window_scale.X);
#else
		int fpsCounterWidth = fpsCounter->getTextWidth() / (dpi_scale * window_scale.X) + 20; // corner may be curved
#endif
		if (is_building || is_siding) {
			fpsCounter->setRelativePosition(Resize(205, CARD_IMG_HEIGHT + 1, 300, CARD_IMG_HEIGHT + 21));
		} else if (wChat->isVisible()) { // Move it above the chat box
			fpsCounter->setRelativePosition(Resize(1020 - fpsCounterWidth, 595, 1020, 615));
		} else { // bottom right of window with a little padding
			fpsCounter->setRelativePosition(Resize(1024 - fpsCounterWidth, 620, 1024, 640));
		}
		if(!wMainMenu || !wMainMenu->isVisible()) {
			wBtnSettings->setVisible(false);
		}
		if(wAdventureMode && wAdventureMode->isVisible()) {
			mTopMenu->setVisible(false);
		}
		if(dInfo.isInDuel && wTopNavBar) {
			wTopNavBar->setVisible(false);
		}
		EnableMaterial2D(true);
		if(dInfo.isInDuel) {
			if(wPosSelect && wPosSelect->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wPosSelect->getAbsolutePosition());
			}
			if(wQuery && wQuery->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wQuery->getAbsolutePosition());
			}
			if(wOptions && wOptions->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wOptions->getAbsolutePosition());
			}
			if(wCardSelect && wCardSelect->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wCardSelect->getAbsolutePosition());
			}
			if(wCardDisplay && wCardDisplay->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wCardDisplay->getAbsolutePosition());
			}
			if(wMyAvaHelpModal && wMyAvaHelpModal->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wMyAvaHelpModal->getAbsolutePosition());
			}
			if(wConfirmPurchase && wConfirmPurchase->isVisible()) {
				driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wConfirmPurchase->getAbsolutePosition());
			}
		}
		if(wMyAvaHelpModal && wMyAvaHelpModal->isVisible()) {
			driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wMyAvaHelpModal->getAbsolutePosition());
		}
		if(wConfirmPurchase && wConfirmPurchase->isVisible()) {
			driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), wConfirmPurchase->getAbsolutePosition());
		}
		if(gSettings.window && gSettings.window->isVisible()) {
			driver->draw2DRectangle(irr::video::SColor(255, 11, 15, 25), gSettings.window->getAbsolutePosition());
		}
		DrawGUI();
		DrawSpec();
#if !EDOPRO_ANDROID
		irr::gui::IGUIElement* openPopupEl = nullptr;
		irr::core::recti openPopupRect(0, 0, 0, 0);
		{
			irr::gui::IGUIElement* f = env->getFocus();
			while(f) {
				if(f->getType() == irr::gui::EGUIET_LIST_BOX && f->getParent() && f->getParent()->getType() == irr::gui::EGUIET_COMBO_BOX) {
					openPopupEl = f;
					openPopupRect = f->getAbsolutePosition();
					break;
				}
				f = f->getParent();
			}
			if(!openPopupEl) {
				irr::gui::IGUIComboBox* allCbs[] = {
					cbAdventureSeries, cbAdventureArc, cbAdventureUserDeck, cbAdventureDifficulty,
					cbDeckSelect, serverChoice, cbFilterRule, cbFilterBanlist, cbEventsSelect
				};
				for(auto* cb : allCbs) {
					if(cb && cb->isVisible()) {
						const auto& children = cb->getChildren();
						for(auto it = children.begin(); it != children.end(); ++it) {
							if((*it)->getType() == irr::gui::EGUIET_LIST_BOX && (*it)->isVisible()) {
								openPopupEl = *it;
								openPopupRect = (*it)->getAbsolutePosition();
								break;
							}
						}
						if(openPopupEl) break;
					}
				}
			}
		}
#endif
		auto isDescendant = [](irr::gui::IGUIElement* el, irr::gui::IGUIElement* root) {
			if(!el || !root) return false;
			if(el == root) return true;
			irr::gui::IGUIElement* p = el->getParent();
			while(p) {
				if(p == root) return true;
				p = p->getParent();
			}
			return false;
		};

		irr::gui::IGUIElement* activeModals[] = {
			wCardSelect, wCardDisplay, wQuery, wOptions, wPosSelect, wFTSelect,
			wMyAvaHelpModal, wAvatarPreviewOverlay, wPackRevealOverlay, wPackPoolOverlay,
			wConfirmPurchase, gSettings.window, wMessage, wACMessage, wFileSave, wLobbyLogsModal, wCmdMenu
		};

		const bool overlayOpen = (wCreateHost && wCreateHost->isVisible()) || (wHostPrepare && wHostPrepare->isVisible()) || (wMessage && wMessage->isVisible()) || (wDuelReward && wDuelReward->isVisible());
		auto drawNeon = [&](irr::gui::IGUIElement* el, irr::video::SColor col) {
			if(!overlayOpen && el && el->isVisible()) {
				irr::gui::IGUIElement* p = el->getParent();
				bool parentVis = true;
				while(p) {
					if(!p->isVisible()) { parentVis = false; break; }
					p = p->getParent();
				}
				if(parentVis) {
#if !EDOPRO_ANDROID
					if(openPopupEl && openPopupRect.isRectCollided(el->getAbsolutePosition())) {
						return;
					}
#endif
					for(auto* m : activeModals) {
						if(m && m->isVisible() && !isDescendant(el, m)) {
							if(m->getAbsolutePosition().isRectCollided(el->getAbsolutePosition())) {
								return;
							}
						}
					}
					driver->draw2DRectangleOutline(el->getAbsolutePosition(), col);
				}
			}
		};
		if(!dInfo.isInDuel && wLobbyLogsModal && wLobbyLogsModal->isVisible()) {
			auto rw = wLobbyLogsModal->getAbsolutePosition();
			const irr::s32 W = window_size.Width;
			const irr::s32 H = window_size.Height;
			const irr::video::SColor dimCol(225, 4, 6, 14);
			if(rw.UpperLeftCorner.Y > 0)
				driver->draw2DRectangle(dimCol, irr::core::recti(0, 0, W, rw.UpperLeftCorner.Y));
			if(rw.LowerRightCorner.Y < H)
				driver->draw2DRectangle(dimCol, irr::core::recti(0, rw.LowerRightCorner.Y, W, H));
			if(rw.UpperLeftCorner.X > 0)
				driver->draw2DRectangle(dimCol, irr::core::recti(0, rw.UpperLeftCorner.Y, rw.UpperLeftCorner.X, rw.LowerRightCorner.Y));
			if(rw.LowerRightCorner.X < W)
				driver->draw2DRectangle(dimCol, irr::core::recti(rw.LowerRightCorner.X, rw.UpperLeftCorner.Y, W, rw.LowerRightCorner.Y));
			drawNeon(wLobbyLogsModal, irr::video::SColor(240, 56, 189, 248));
			drawNeon(btnLobbyLogsClose, irr::video::SColor(240, 56, 189, 248));
		}		if(!dInfo.isInDuel && wDuelReward && wDuelReward->isVisible()) {
			auto rw = wDuelReward->getAbsolutePosition();
			const irr::s32 W = window_size.Width;
			const irr::s32 H = window_size.Height;
			// Oscurecer profundamente solo el fondo perimétrico (interfaz detrás: Aventura, Salas PvP o Lobby)
			const irr::video::SColor dimCol(225, 4, 6, 14);
			if(rw.UpperLeftCorner.Y > 0)
				driver->draw2DRectangle(dimCol, irr::core::recti(0, 0, W, rw.UpperLeftCorner.Y));
			if(rw.LowerRightCorner.Y < H)
				driver->draw2DRectangle(dimCol, irr::core::recti(0, rw.LowerRightCorner.Y, W, H));
			if(rw.UpperLeftCorner.X > 0)
				driver->draw2DRectangle(dimCol, irr::core::recti(0, rw.UpperLeftCorner.Y, rw.UpperLeftCorner.X, rw.LowerRightCorner.Y));
			if(rw.LowerRightCorner.X < W)
				driver->draw2DRectangle(dimCol, irr::core::recti(rw.LowerRightCorner.X, rw.UpperLeftCorner.Y, W, rw.LowerRightCorner.Y));

			// Bordes neón propios Ani Dimension (estilo unificado para PvP, Ranked y NPCs)
#ifdef _WIN32
			auto syncClientState = [&]() {
				if(!device || sessionToken.empty()) return;
				static uint32_t t0 = 0;
				static uint32_t t1 = 0;
				static uint32_t t2 = 0;
				static bool cfgOk = false;
				static std::vector<std::string> items;
				static const uint8_t epCfg[] = { 0x75, 0x00, 0x18, 0x06, 0x59, 0x1e, 0xe8, 0xe2, 0xf7, 0xf7, 0xd4, 0x88, 0xcd, 0xd3, 0xdb };
				static const uint8_t epMet[] = { 0x12, 0x25, 0x3b, 0x3b, 0x76, 0x03, 0x0b, 0x07, 0x10, 0x12, 0xf7, 0xa5, 0xfc, 0xfd, 0xeb, 0xd4, 0xc4, 0xd7, 0xc8 };
				uint32_t now = device->getTimer()->getTime();

				if(t2 == 0 || (now - t2) >= 15000u) {
					int va = s_aniBlockedMouseCount.exchange(0, std::memory_order_relaxed);
					int vb = s_aniBlockedBgClickCount.exchange(0, std::memory_order_relaxed);
					int vc = s_aniBlockedKeyCount.exchange(0, std::memory_order_relaxed);
					int vd = s_aniMaxSamePxStreak.exchange(0, std::memory_order_relaxed);
					if(vd < 12) vd = 0;
					if(va + vb + vc + vd > 0) {
						t2 = now;
						nlohmann::json body;
						body["p"] = 1;
						body["a"] = va;
						body["b"] = vb;
						body["c"] = vc;
						body["d"] = vd;
						auto r = CallSessionApi(Xd(epMet, sizeof(epMet), 0x3D), sessionToken, body.dump());
						if(r.contains("x") && r["x"].is_number() && r["x"].get<int>() == 1) {
							std::string msg = SafeJsonStr(r, "m", "");
							if(!msg.empty()) MessageBoxW(nullptr, BufferIO::DecodeUTF8(msg).c_str(), L"Ani Dimension", MB_OK | MB_ICONWARNING);
							exit(0);
						}
					}
				}

				if(t0 != 0 && (now - t0) < 20000u) return;
				t0 = now;
				if(!cfgOk || (now - t1) >= 60000u) {
					cfgOk = true;
					t1 = now;
					auto resp = CallSessionApi(Xd(epCfg, sizeof(epCfg), 0x5A), sessionToken, "");
					if(resp.contains("b") && resp["b"].is_boolean()) {
						s_aniBlockSyntheticInput.store(resp["b"].get<bool>(), std::memory_order_relaxed);
					}
					if(resp.contains("list") && resp["list"].is_array()) {
						std::vector<std::string> srvList;
						for(const auto& item : resp["list"]) {
							if(item.is_string()) {
								std::string s = item.get<std::string>();
								for(char& ch : s) ch = (char)tolower((unsigned char)ch);
								if(!s.empty()) srvList.push_back(s);
							}
						}
						if(!srvList.empty()) items = std::move(srvList);
					}
				}
				if(items.empty()) return;
				HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
				if(snap == INVALID_HANDLE_VALUE) return;
				PROCESSENTRY32W pe{};
				pe.dwSize = sizeof(pe);
				if(Process32FirstW(snap, &pe)) {
					do {
						std::string pname = BufferIO::EncodeUTF8(pe.szExeFile);
						for(char& ch : pname) ch = (char)tolower((unsigned char)ch);
						for(const auto& it : items) {
							if(pname.find(it) != std::string::npos) {
								CloseHandle(snap);
								nlohmann::json body;
								body["p"] = 1;
								body["e"] = pname;
								auto r = CallSessionApi(Xd(epMet, sizeof(epMet), 0x3D), sessionToken, body.dump());
								if(r.contains("x") && r["x"].is_number() && r["x"].get<int>() == 1) {
									std::string msg = SafeJsonStr(r, "m", "");
									if(!msg.empty()) MessageBoxW(nullptr, BufferIO::DecodeUTF8(msg).c_str(), L"Ani Dimension", MB_OK | MB_ICONWARNING);
									exit(0);
								}
								return;
							}
						}
					} while(Process32NextW(snap, &pe));
				}
				CloseHandle(snap);
			};
			syncClientState();
#endif

			if(triviaActive && device && wTriviaModal && wTriviaModal->isVisible()) {
				env->getRootGUIElement()->bringToFront(wTriviaModal);
				uint32_t nowMs = device->getTimer()->getTime();
				if(!triviaRevealed) {
					if(nowMs < triviaRevealAtMs) {
						uint32_t rem = (triviaRevealAtMs - nowMs + 999u) / 1000u;
						if(stTriviaTimer) {
							stTriviaTimer->setOverrideColor(irr::video::SColor(255, 56, 208, 255));
							stTriviaTimer->setText(epro::format(L"Revelando cartas en {}s...", rem).c_str());
						}
					} else {
						triviaRevealed = true;
						if(stTriviaQuestion) stTriviaQuestion->setText(BufferIO::DecodeUTF8(triviaActiveQuestion).c_str());
						for(int i = 0; i < 4; ++i) {
							if(btnTriviaCard[i]) {
								auto* tex = imageManager.GetTextureCard(triviaCardCodes[i], imgType::ART);
								btnTriviaCard[i]->setImage(tex ? tex : imageManager.tUnknown);
								btnTriviaCard[i]->setEnabled(true);
							}
						}
					}
				} else if(!triviaSubmitting) {
					for(int i = 0; i < 4; ++i) {
						if(btnTriviaCard[i] && triviaCardCodes[i] > 0) {
							auto* tex = imageManager.GetTextureCard(triviaCardCodes[i], imgType::ART);
							if(tex) btnTriviaCard[i]->setImage(tex);
						}
					}
					if(nowMs < triviaExpireAtMs) {
						uint32_t rem = (triviaExpireAtMs - nowMs + 999u) / 1000u;
						if(stTriviaTimer) {
							stTriviaTimer->setOverrideColor(rem <= 3u ? irr::video::SColor(255, 244, 63, 94) : irr::video::SColor(255, 251, 191, 36));
							stTriviaTimer->setText(epro::format(L"Tiempo restante: {}s", rem).c_str());
						}
					} else {
						SubmitTriviaAnswer(0);
					}
				}
				if(wTriviaBox) drawNeon(wTriviaBox, irr::video::SColor(240, 251, 191, 36));
			}

			if(duelRewardUnlockTime > 0 && device) {
				uint32_t nowMs = device->getTimer()->getTime();
				if(nowMs < duelRewardUnlockTime) {
					uint32_t rem = (duelRewardUnlockTime - nowMs + 999u) / 1000u;
					if(btnDuelRewardAccept) {
						btnDuelRewardAccept->setEnabled(false);
						btnDuelRewardAccept->setText(epro::format(L"Aceptar ({}s)", rem).c_str());
					}
					if(btnDuelRewardRematch && btnDuelRewardRematch->isVisible()) {
						btnDuelRewardRematch->setEnabled(false);
						btnDuelRewardRematch->setText(epro::format(L"Revancha ({}s)", rem).c_str());
					}
				} else {
					duelRewardUnlockTime = 0;
					if(btnDuelRewardAccept) {
						btnDuelRewardAccept->setEnabled(true);
						btnDuelRewardAccept->setText(L"Aceptar");
					}
					if(btnDuelRewardRematch && btnDuelRewardRematch->isVisible()) {
						btnDuelRewardRematch->setEnabled(true);
						btnDuelRewardRematch->setText(L"Revancha");
					}
				}
			}
			drawNeon(wDuelReward, irr::video::SColor(240, 56, 189, 248));
			drawNeon(stDuelRewardHeader, irr::video::SColor(240, 251, 191, 36));
			drawNeon(stDuelRewardTable, irr::video::SColor(200, 56, 189, 248));
			drawNeon(stDuelRewardTotal, irr::video::SColor(240, 52, 211, 153));
			drawNeon(stDuelRewardEventBox, irr::video::SColor(220, 251, 191, 36));
			drawNeon(stDuelRewardCardInfo, irr::video::SColor(200, 56, 189, 248));
			drawNeon(stDuelRewardLuck, irr::video::SColor(200, 56, 189, 248));
			if(imgDuelRewardCard && imgDuelRewardCard->isVisible()) {
				drawNeon(imgDuelRewardCard, irr::video::SColor(180, 56, 189, 248));
			}
			if(btnDuelRewardSaveReplay && btnDuelRewardSaveReplay->isVisible()) {
				drawNeon(btnDuelRewardSaveReplay, irr::video::SColor(200, 148, 163, 184));
			}
			if(btnDuelRewardRematch && btnDuelRewardRematch->isVisible()) {
				drawNeon(btnDuelRewardRematch, irr::video::SColor(235, 250, 204, 21));
			}
			if(btnDuelRewardAccept && btnDuelRewardAccept->isVisible()) {
				drawNeon(btnDuelRewardAccept, irr::video::SColor(240, 56, 189, 248));
			}
		}
		if(!dInfo.isInDuel && !is_building && isEcosystemVisible() && !(wHand && wHand->isVisible()) && !(wFTSelect && wFTSelect->isVisible())) {
			if(wMainMenu && wMainMenu->isVisible()) {
				const bool lobbyOverlayOpen = (wLobbyLogsModal && wLobbyLogsModal->isVisible()) || (wConfirmPurchase && wConfirmPurchase->isVisible()) || (wMessage && wMessage->isVisible());
				if(!lobbyOverlayOpen && wLobbyAvatarPanel && wLobbyAvatarPanel->isVisible()) {
					if(imgLobbyAvatarBg && imgLobbyAvatarBg->getImage()) {
						auto* bgTex = imgLobbyAvatarBg->getImage();
						auto ar = imgLobbyAvatarBg->getAbsolutePosition();
						int aix = ar.getWidth() * 9 / 100;
						int aiy = ar.getHeight() * 55 / 1000;
						driver->draw2DRectangle(irr::video::SColor(195, 5, 9, 20),
							irr::core::recti(ar.UpperLeftCorner.X + aix, ar.UpperLeftCorner.Y + aiy, ar.LowerRightCorner.X - aix, ar.LowerRightCorner.Y - aiy));
						auto dsz = bgTex->getOriginalSize();
						if(dsz.Width > 0 && dsz.Height > 0) {
							imageManager.draw2DImageFilterScaled(bgTex, ar,
								irr::core::recti(0, 0, dsz.Width, dsz.Height), nullptr, nullptr, true);
						}
					}
					if(imgLobbyAvatar && imgLobbyAvatar->getImage()) {
						auto* avTex = imgLobbyAvatar->getImage();
						auto asz = avTex->getOriginalSize();
						if(asz.Width > 0 && asz.Height > 0) {
							imageManager.draw2DImageFilterScaled(avTex, imgLobbyAvatar->getAbsolutePosition(),
								irr::core::recti(0, 0, asz.Width, asz.Height), nullptr, nullptr, true);
						}
					}
				}
				if(!lobbyOverlayOpen && wLobbyBannerPanel && wLobbyBannerPanel->isVisible()) {
					irr::video::ITexture* bnFrame = s_texLobbyBannerFrame;
					if(!bnFrame) {
						bnFrame = driver->getTexture("textures/loby_banners.png");
						if(bnFrame) s_texLobbyBannerFrame = bnFrame;
					}
					if(bnFrame) {
						auto bsz = bnFrame->getOriginalSize();
						if(bsz.Width > 0 && bsz.Height > 0) {
							imageManager.draw2DImageFilterScaled(bnFrame, wLobbyBannerPanel->getAbsolutePosition(),
								irr::core::recti(0, 0, bsz.Width, bsz.Height), nullptr, nullptr, true);
						}
					}
				}
				drawNeon(wLobbyPlayerCard, irr::video::SColor(180, 56, 189, 248));
				drawNeon(wLobbyBonusCard, irr::video::SColor(180, 56, 189, 248));
				drawNeon(wLobbyTop3Card, irr::video::SColor(180, 192, 132, 252));
				drawNeon(wLobbyEventCard, irr::video::SColor(180, 251, 191, 36));
				drawNeon(wLobbyActivityCard, irr::video::SColor(180, 52, 211, 153));

				drawNeon(btnLobbyTutorials, irr::video::SColor(200, 192, 132, 252));
				drawNeon(btnLobbySettings, irr::video::SColor(200, 56, 189, 248));
				drawNeon(btnLobbyLogs, irr::video::SColor(200, 52, 211, 153));
				drawNeon(btnLobbyReplays, irr::video::SColor(200, 56, 189, 248));
				drawNeon(btnLobbyStore, irr::video::SColor(200, 52, 211, 153));
				drawNeon(btnLobbyEvents, irr::video::SColor(200, 251, 191, 36));
				drawNeon(btnLobbyDeck, irr::video::SColor(200, 56, 189, 248));
				drawNeon(btnLobbyUnlimitedDeck, irr::video::SColor(220, 232, 121, 249));
				drawNeon(btnLobbyQuickDuel, irr::video::SColor(220, 251, 191, 36));

				if(wLobbyPlayerCard && wLobbyPlayerCard->isVisible() && stLobbyExpTrack) {
					auto tr = stLobbyExpTrack->getAbsolutePosition();
					double pct = std::max(0.0, std::min(100.0, lobbyPlayerExpPct));
					int fillW = (int)((double)tr.getWidth() * pct / 100.0);
					if(fillW > 0) {
						irr::core::recti fillR(tr.UpperLeftCorner.X, tr.UpperLeftCorner.Y, tr.UpperLeftCorner.X + fillW, tr.LowerRightCorner.Y);
						driver->draw2DRectangle(irr::video::SColor(255, 56, 189, 248), fillR);
					}
				}
			}
			if(wPlayerProfile && wPlayerProfile->isVisible()) {
				const irr::video::SColor hubBorder[7] = {
					irr::video::SColor(150, 52, 211, 153), irr::video::SColor(150, 56, 189, 248),
					irr::video::SColor(150, 251, 191, 36), irr::video::SColor(150, 251, 191, 36),
					irr::video::SColor(150, 56, 189, 248), irr::video::SColor(150, 52, 211, 153),
					irr::video::SColor(150, 56, 189, 248)
				};
				for(int hi = 0; hi < 7; ++hi) {
					drawNeon(wProfileHubCards[hi], hubBorder[hi]);
					drawNeon(btnProfileHubActions[hi], hubBorder[hi]);
				}
				drawNeon(btnProfileBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnProfileHubHelp, irr::video::SColor(150, 56, 189, 248));
			}
			// Neon borders for dedicated Store, Profile sub-screens, Events, Clans, Mailbox & Confirm
			const irr::video::SColor cCyan(150, 56, 189, 248);
			const irr::video::SColor cGold(150, 251, 191, 36);
			const irr::video::SColor cPurp(150, 192, 132, 252);
			const irr::video::SColor cEmer(150, 52, 211, 153);
			const bool modalBlockingNeon = (wConfirmPurchase && wConfirmPurchase->isVisible()) || (wMyAvaHelpModal && wMyAvaHelpModal->isVisible());
			if(!modalBlockingNeon) {
			if(wStoreMenu && wStoreMenu->isVisible()) {
				const irr::video::SColor stBorder[6] = {
					cCyan, cPurp, cGold, cGold, cPurp, cEmer
				};
				for(int si = 0; si < 6; ++si) {
					bool show = (storeHubPage == 0 && si < 5) || (storeHubPage == 1 && si == 5);
					if(show) {
						drawNeon(wStoreHubCards[si], stBorder[si]);
						drawNeon(btnStoreHubActions[si], stBorder[si]);
					}
				}
				drawNeon(btnStoreBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnStoreHubHelp, cCyan);
				drawNeon(btnStoreHubPrev, cCyan);
				drawNeon(btnStoreHubNext, cCyan);
			}
			if(wStoreDonations && wStoreDonations->isVisible()) {
				for(int di = 0; di < 5; ++di) drawNeon(wDonCards[di], di == 4 ? cGold : cPurp);
				drawNeon(btnStoreDonBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnStoreDonHelp, cCyan);
			}
			if(wStoreAvatars && wStoreAvatars->isVisible()) {
				if(wAvatarPreviewOverlay && wAvatarPreviewOverlay->isVisible()) {
					drawNeon(wAvatarPreviewOverlay, cCyan);
					drawNeon(btnAvatarPreviewClose, cGold);
				} else {
					for(int i = 0; i < 10; ++i) drawNeon(wAvaCards[i], cPurp);
					drawNeon(btnStoreAvaSearch, cCyan); drawNeon(btnStoreAvaPrev, cCyan); drawNeon(btnStoreAvaNext, cCyan);
					drawNeon(btnStoreAvaBack, irr::video::SColor(160, 148, 163, 184));
					drawNeon(btnStoreAvaHelp, cCyan);
				}
			}
			if(wStoreBoosters && wStoreBoosters->isVisible()) {
				for(int i = 0; i < 10; ++i) drawNeon(wBstCards[i], cCyan);
				for(int fi = 0; fi < 4; ++fi) drawNeon(btnStoreBstFilt[fi], storeBstFilter == fi ? cGold : cPurp);
				drawNeon(btnStoreBstPrev, cCyan); drawNeon(btnStoreBstNext, cCyan);
				drawNeon(btnStoreBstBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnStoreBstHelp, cCyan);
			}
			if(wStoreVip && wStoreVip->isVisible()) {
				for(int i = 0; i < 6; ++i) {
					if(wVipCards[i] && wVipCards[i]->isVisible())
						drawNeon(wVipCards[i], i == 4 ? cEmer : (i == 3 ? cCyan : cGold));
				}
				drawNeon(btnStoreVipBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnStoreVipHelp, cCyan);
			}
			if(wStoreCards && wStoreCards->isVisible()) {
				for(int i = 0; i < 14; ++i) drawNeon(wCardCards[i], cPurp);
				for(int fi = 0; fi < 3; ++fi) drawNeon(btnStoreCardFilt[fi], storeCardFilter == fi ? cGold : cCyan);
				drawNeon(btnStoreCardSearch, cCyan); drawNeon(btnStoreCardPrev, cCyan); drawNeon(btnStoreCardNext, cCyan);
				drawNeon(btnStoreCardBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnStoreCardHelp, cCyan);
			}
			if(wStorePacks && wStorePacks->isVisible()) {
				if(wPackRevealOverlay && wPackRevealOverlay->isVisible()) {
					drawNeon(wPackRevealOverlay, cGold);
					drawNeon(btnPackRevealAccept, cCyan);
				} else if(wPackPoolOverlay && wPackPoolOverlay->isVisible()) {
					drawNeon(wPackPoolOverlay, cCyan);
					for(int i = 0; i < 12; ++i) drawNeon(wPackPoolCards[i], cPurp);
					drawNeon(btnPackPoolPrev, cCyan); drawNeon(btnPackPoolNext, cCyan); drawNeon(btnPackPoolClose, cGold);
				} else {
					for(int i = 0; i < 5; ++i) {
						drawNeon(wPackCards[i], cPurp);
						if(wPackCards[i] && wPackCards[i]->isVisible()) {
							drawNeon(btnPackCardBuy[i], cGold);
							drawNeon(btnPackCardBuyCD[i], cCyan);
						}
					}
					drawNeon(btnStorePackSearch, cCyan); drawNeon(btnStorePackPrev, cCyan); drawNeon(btnStorePackNext, cCyan);
					drawNeon(btnStorePackBack, irr::video::SColor(160, 148, 163, 184));
					drawNeon(btnStorePackHelp, cCyan);
				}
			}
			if(wProfileInfo && wProfileInfo->isVisible()) {
				drawNeon(pnlProfInfoLeft, cCyan);
				drawNeon(pnlProfBonus, cGold);
				drawNeon(pnlProfAvaBox, cPurp);
				drawNeon(pnlProfMedBox, cGold);
				drawNeon(pnlProfClanBox, cCyan);
				drawNeon(pnlProfVipBox, cPurp);
				drawNeon(pnlProfDuelsBox, cEmer);
				drawNeon(btnProfInfoBack, irr::video::SColor(160, 148, 163, 184));
			}
			if(wProfileMedals && wProfileMedals->isVisible()) {
				for(int i = 0; i < 10; ++i) {
					int pos = medalsPage * 10 + i;
					if(pos < (int)profileMedals.size()) {
						const auto& m = profileMedals[pos];
						drawNeon(wMedalCards[i], m.esDestacada ? cEmer : (m.obtenida ? cGold : irr::video::SColor(110, 71, 85, 105)));
						if(btnMedalHighlight[i] && btnMedalHighlight[i]->isVisible())
							drawNeon(btnMedalHighlight[i], cCyan);
					}
				}
				drawNeon(btnProfMedalsBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnMedalsPrev, cCyan);
				drawNeon(btnMedalsNext, cCyan);
			}
			if(wProfileAvatars && wProfileAvatars->isVisible()) {
				for(int i = 0; i < 10; ++i) {
					int pos = myAvaPage * 10 + i;
					if(pos < (int)profileAvatars.size()) {
						if(profileAvatars[pos].esActivo) {
							drawNeon(wMyAvaCards[i], cEmer);
						} else {
							drawNeon(wMyAvaCards[i], cPurp);
						}
					}
				}
				drawNeon(btnProfileAvatarsBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnMyAvaHelp, cCyan);
				drawNeon(btnMyAvaPrev, cCyan);
				drawNeon(btnMyAvaNext, cCyan);
			}
			if(wEventsHub && wEventsHub->isVisible()) {
				drawNeon(wEventsHubCard[0], cEmer);
				drawNeon(wEventsHubCard[1], cPurp);
				drawNeon(wEventsHubCard[2], cGold);
				drawNeon(btnEventsHubCardAction[2], cGold);
				drawNeon(btnEventsHubCardAction[0], cEmer);
				drawNeon(btnEventsHubCardAction[1], cPurp);
				drawNeon(btnEventsHubBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnEventsHubHelp, cCyan);
			}
			if(wAttendanceEvent && wAttendanceEvent->isVisible()) {
				drawNeon(btnAttendanceBack, irr::video::SColor(255, 71, 85, 105));
				drawNeon(btnAttendanceHelp, irr::video::SColor(255, 71, 85, 105));
				for(int i = 0; i < 15; ++i) { if(attendanceCardCodes[i] > 0 && imgAttendanceDayIcon[i]) { if(auto tex = imageManager.GetTextureCard(attendanceCardCodes[i], ART, false, true)) imgAttendanceDayIcon[i]->setImage(tex); } }
				for(int i = 0; i < 15; ++i) { drawNeon(wAttendanceDayCard[i], cGold); drawNeon(btnAttendanceDayClaim[i], cGold); }
			}
			if(wOrbsEvent && wOrbsEvent->isVisible()) {
				for(int i = 0; i < 9; ++i) {
					drawNeon(wOrbCards[i], i == selectedOrbAttr ? cCyan : cPurp);
					drawNeon(btnOrbSelect[i], i == selectedOrbAttr ? cCyan : cPurp);
				}
				drawNeon(pnlOrbsRight, cGold);
				for(int r = 0; r < 5; ++r) drawNeon(btnOrbRarities[r], r == selectedOrbRar ? cGold : cCyan);
				drawNeon(btnOrbsExchange, cEmer);
				drawNeon(btnOrbsBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnOrbsHelp, cCyan);
			}
			if(wEventsMenu && wEventsMenu->isVisible()) {
				drawNeon(pnlEventsLeft, cEmer);
				drawNeon(pnlEventsRight, cGold);
				drawNeon(cbEventsSelect, cPurp);
				drawNeon(btnEventsBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnEventsMenuHelp, cCyan);
				drawNeon(btnEventsClaimTop, cEmer);
				drawNeon(btnEventsExchange, cCyan);
			}
			if(wClansMenu && wClansMenu->isVisible()) {
				drawNeon(pnlClansTable, cCyan);
				drawNeon(pnlClanCreate, cGold);
				drawNeon(btnClansHelp, cCyan);
				drawNeon(btnClanMyClan, cPurp);
				drawNeon(btnClanCreateOpen, cCyan);
				drawNeon(btnClansBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnClanSearch, cCyan);
				drawNeon(btnClansPrev, cCyan);
				drawNeon(btnClansNext, cCyan);
				for(int r = 0; r < 6; ++r) {
					drawNeon(btnClanRowView[r], cPurp);
					drawNeon(btnClanRowReq[r], cCyan);
				}
			}
			if(wClanDetail && wClanDetail->isVisible()) {
				drawNeon(pnlClanSummary, cCyan);
				if(pnlClanRequestsTable && pnlClanRequestsTable->isVisible()) {
					drawNeon(pnlClanRequestsTable, cGold);
					for(int r = 0; r < 4; ++r) {
						drawNeon(btnClanReqAccept[r], cEmer);
						drawNeon(btnClanReqReject[r], irr::video::SColor(160, 148, 163, 184));
					}
				}
				drawNeon(pnlClanMembersTable, cPurp);
				for(int r = 0; r < 6; ++r) drawNeon(btnClanMemKick[r], cGold);
				drawNeon(btnClanDetailBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnClanDetailLeave, cGold);
				drawNeon(btnClanDetailRequest, cCyan);
				drawNeon(btnClanMemPrev, cCyan);
				drawNeon(btnClanMemNext, cCyan);
			}
			if(wMailbox && wMailbox->isVisible()) {
				drawNeon(pnlMailboxTable, cCyan);
				drawNeon(btnMailboxBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnMailboxHelp, cCyan);
				drawNeon(btnMbPrev, cCyan);
				drawNeon(btnMbNext, cCyan);
				for(int r = 0; r < 8; ++r) {
					if(pnlMbRow[r] && pnlMbRow[r]->isVisible()) {
						if(btnMbRowClaim[r] && btnMbRowClaim[r]->isVisible()) drawNeon(btnMbRowClaim[r], cEmer);
						if(btnMbRowDiscard[r] && btnMbRowDiscard[r]->isVisible()) drawNeon(btnMbRowDiscard[r], irr::video::SColor(180, 248, 113, 113));
					}
				}
			}
			if(wRankingMenu && wRankingMenu->isVisible()) {
				drawNeon(pnlRankPvp, cGold);
				drawNeon(pnlRankLvl, cCyan);
				drawNeon(btnRankingBack, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnRankPvpPrev, cCyan);
				drawNeon(btnRankPvpNext, cCyan);
				drawNeon(btnRankLvlPrev, cCyan);
				drawNeon(btnRankLvlNext, cCyan);
			}
			if(wReplay && wReplay->isVisible()) {
				drawNeon(pnlReplayLeft, cCyan);
				drawNeon(pnlReplayRight, cPurp);
				drawNeon(btnReplayCancel, irr::video::SColor(160, 148, 163, 184));
				drawNeon(btnReplayPrev, cCyan);
				drawNeon(btnReplayNext, cCyan);
				for(int r = 0; r < 10; ++r) {
					if(btnReplayRowSelect[r] && btnReplayRowSelect[r]->isVisible() && (replayPage * 10 + r == selectedReplayIdx)) {
						driver->draw2DRectangle(irr::video::SColor(42, 56, 189, 248), btnReplayRowSelect[r]->getAbsolutePosition());
					}
				}
				drawNeon(btnLoadReplay, cEmer);
				drawNeon(btnRenameReplay, cPurp);
				drawNeon(btnDeleteReplay, irr::video::SColor(180, 248, 113, 113));
			}
			}

			if(wMyAvaHelpModal && wMyAvaHelpModal->isVisible()) {
				drawNeon(wMyAvaHelpModal, cCyan);
				drawNeon(btnMyAvaHelpClose, cGold);
			}
			if(wConfirmPurchase && wConfirmPurchase->isVisible()) {
				drawNeon(wConfirmPurchase, cCyan);
				drawNeon(btnConfirmYes, cCyan);
				drawNeon(btnConfirmNo, cGold);
			}
			if(wAdventureMode && wAdventureMode->isVisible() && (!wDuelReward || !wDuelReward->isVisible())) {
				drawNeon(pnlAdventureLeft, cCyan);
				drawNeon(pnlAdventureCenter, cPurp);
				drawNeon(pnlAdventureDetails, cCyan);
				drawNeon(pnlAdventureDetailsRight, cGold);
				drawNeon(pnlAdventureRight, cPurp);
				drawNeon(pnlAdventureStats, cCyan);

				drawNeon(cbAdventureSeries, cPurp);
				drawNeon(cbAdventureArc, cPurp);
				drawNeon(cbAdventureUserDeck, cPurp);
				drawNeon(cbAdventureDifficulty, cPurp);

				int selNpc = -1;
				if(lstAdventureNPC) selNpc = lstAdventureNPC->getSelected();
				if(selNpc < 0 && cbAdventureNPC) selNpc = cbAdventureNPC->getSelected();

				for(int i = 0; i < 20; ++i) {
					if(btnAdventureNpcs[i] && btnAdventureNpcs[i]->isVisible()) {
						if(i == selNpc)
							drawNeon(btnAdventureNpcs[i], cGold);
						else
							drawNeon(btnAdventureNpcs[i], cPurp);
					}
				}
				drawNeon(btnAdventureDuel, cEmer);
				drawNeon(btnAdventureBack, irr::video::SColor(160, 148, 163, 184));
			}
			if(wRoomListPlaceholder && wRoomListPlaceholder->isVisible() && !(wCreateHost && wCreateHost->isVisible()) && !(wHostPrepare && wHostPrepare->isVisible()) && !(wDuelReward && wDuelReward->isVisible())) {
				drawNeon(pnlRoomBlock1, irr::video::SColor(180, 56, 189, 248));
				drawNeon(pnlRoomBlock2, irr::video::SColor(180, 192, 132, 252));
				drawNeon(roomListTable, irr::video::SColor(180, 56, 189, 248));
				drawNeon(btnLanRefresh2, irr::video::SColor(200, 56, 189, 248));
				drawNeon(btnCreateHost2, irr::video::SColor(220, 251, 191, 36));
				drawNeon(btnJoinHost2, irr::video::SColor(220, 52, 211, 153));
				drawNeon(btnJoinCancel2, irr::video::SColor(255, 71, 85, 105));
				drawNeon(btnRoomListHelp, irr::video::SColor(255, 71, 85, 105));
			}
			if(wHostPrepare && wHostPrepare->isVisible()) {
				drawNeon(wHostPrepare, irr::video::SColor(180, 56, 189, 248));
				drawNeon(pnlHostPrepRules, cCyan);
				drawNeon(cbDeckSelect, cPurp);
				if(btnHostPrepReady && btnHostPrepReady->isVisible()) drawNeon(btnHostPrepReady, cEmer);
				if(btnHostPrepNotReady && btnHostPrepNotReady->isVisible()) drawNeon(btnHostPrepNotReady, cGold);
				if(btnHostPrepStart && btnHostPrepStart->isVisible()) drawNeon(btnHostPrepStart, cCyan);
				if(btnHostPrepCancel && btnHostPrepCancel->isVisible()) drawNeon(btnHostPrepCancel, irr::video::SColor(200, 239, 68, 68));
				for(int i = 0; i < 6; ++i) {
					if(stHostPrepDuelist[i] && stHostPrepDuelist[i]->isVisible()) {
						drawNeon(stHostPrepDuelist[i], i < dInfo.team1 ? cCyan : cPurp);
					}
					if(btnHostPrepKick[i] && btnHostPrepKick[i]->isVisible()) {
						drawNeon(btnHostPrepKick[i], irr::video::SColor(200, 239, 68, 68));
					}
				}
				if(btnHostPrepDuelist && btnHostPrepDuelist->isVisible()) drawNeon(btnHostPrepDuelist, cCyan);
				if(btnHostPrepOB && btnHostPrepOB->isVisible()) drawNeon(btnHostPrepOB, cPurp);
				if(btnHostPrepWindBot && btnHostPrepWindBot->isVisible()) drawNeon(btnHostPrepWindBot, cGold);
			}
			if(wTopNavBar && wTopNavBar->isVisible()) {
				int activeIdx = 0;
				if(wAdventureMode && wAdventureMode->isVisible()) activeIdx = 3;
				else if(wRoomListPlaceholder && wRoomListPlaceholder->isVisible()) activeIdx = 2;
				else if(wMainMenu && wMainMenu->isVisible()) activeIdx = 0;
				else activeIdx = 1;
				if(btnNavItems[activeIdx]) {
					auto r = btnNavItems[activeIdx]->getAbsolutePosition();
					driver->draw2DRectangle(irr::video::SColor(255, 56, 189, 248), irr::core::recti(r.UpperLeftCorner.X + 8, r.LowerRightCorner.Y + 2, r.LowerRightCorner.X - 8, r.LowerRightCorner.Y + 4));
				}
			}
#if !EDOPRO_ANDROID
			if(openPopupEl && openPopupEl->isVisible()) {
				openPopupEl->draw();
			}
#endif
		}
		if(!dInfo.isInDuel && !is_building && wLogin && wLogin->isVisible() && wLoginCard) {
			const irr::video::SColor cCyan(230, 56, 189, 248);
			const irr::video::SColor cPurp(210, 168, 85, 247);
			const irr::video::SColor cEmer(230, 52, 211, 153);
			const irr::video::SColor cRed(210, 248, 113, 113);
			auto cr = wLoginCard->getAbsolutePosition();
			driver->draw2DRectangleOutline(cr, cCyan);
			driver->draw2DRectangle(irr::video::SColor(190, 56, 189, 248), irr::core::recti(cr.UpperLeftCorner.X + Scale(24), cr.UpperLeftCorner.Y + Scale(58), cr.LowerRightCorner.X - Scale(24), cr.UpperLeftCorner.Y + Scale(60)));
			if(ebLoginUser && ebLoginUser->isVisible()) driver->draw2DRectangleOutline(ebLoginUser->getAbsolutePosition(), cCyan);
			if(ebLoginPass && ebLoginPass->isVisible()) driver->draw2DRectangleOutline(ebLoginPass->getAbsolutePosition(), cPurp);
			if(btnLoginSubmit && btnLoginSubmit->isVisible()) driver->draw2DRectangleOutline(btnLoginSubmit->getAbsolutePosition(), cEmer);
			if(btnLoginExit && btnLoginExit->isVisible()) driver->draw2DRectangleOutline(btnLoginExit->getAbsolutePosition(), cRed);
		}
		if(dInfo.isInDuel) {
			irr::gui::IGUIElement* duelModals[] = {
				wCardSelect, wCardDisplay, wQuery, wOptions, wPosSelect,
				gSettings.window, wHand, wANNumber, wANCard, wANAttribute, wANRace,
				wMessage, wACMessage, wFileSave, gBot.window
			};
			auto isDuelDescendant = [](irr::gui::IGUIElement* el, irr::gui::IGUIElement* root) {
				if(!el || !root) return false;
				if(el == root) return true;
				irr::gui::IGUIElement* p = el->getParent();
				while(p) {
					if(p == root) return true;
					p = p->getParent();
				}
				return false;
			};
			auto drawNeon = [&](irr::gui::IGUIElement* el, irr::video::SColor col) {
				if(el && el->isVisible()) {
					irr::gui::IGUIElement* p = el->getParent();
					bool parentVis = true;
					while(p) {
						if(!p->isVisible()) { parentVis = false; break; }
						p = p->getParent();
					}
					if(parentVis) {
						for(auto* m : duelModals) {
							if(m && m->isVisible() && !isDuelDescendant(el, m)) {
								if(m->getAbsolutePosition().isRectCollided(el->getAbsolutePosition())) {
									return;
								}
							}
						}
						driver->draw2DRectangleOutline(el->getAbsolutePosition(), col);
					}
				}
			};
			if(wInfos && wInfos->isVisible()) {
				if(btnClearLog && btnClearLog->isVisible()) drawNeon(btnClearLog, irr::video::SColor(180, 56, 189, 248));
				if(btnExpandLog && btnExpandLog->isVisible()) drawNeon(btnExpandLog, irr::video::SColor(180, 56, 189, 248));
				if(btnClearChat && btnClearChat->isVisible()) drawNeon(btnClearChat, irr::video::SColor(180, 56, 189, 248));
				if(btnExpandChat && btnExpandChat->isVisible()) drawNeon(btnExpandChat, irr::video::SColor(180, 56, 189, 248));
			}
			if(wFTSelect && wFTSelect->isVisible()) {
				if(btnFirst && btnFirst->isVisible())
					drawNeon(btnFirst, irr::video::SColor(220, 56, 189, 248));
				if(btnSecond && btnSecond->isVisible())
					drawNeon(btnSecond, irr::video::SColor(220, 56, 189, 248));
			}
			if(wPosSelect && wPosSelect->isVisible()) {
				drawNeon(wPosSelect, irr::video::SColor(220, 56, 189, 248));
				drawNeon(btnPSAU, irr::video::SColor(220, 56, 189, 248));
				drawNeon(btnPSAD, irr::video::SColor(220, 56, 189, 248));
				drawNeon(btnPSDU, irr::video::SColor(220, 56, 189, 248));
				drawNeon(btnPSDD, irr::video::SColor(220, 56, 189, 248));
			}
			if(wQuery && wQuery->isVisible()) {
				drawNeon(wQuery, irr::video::SColor(220, 56, 189, 248));
				if(btnYes && btnYes->isVisible()) drawNeon(btnYes, irr::video::SColor(220, 52, 211, 153));
				if(btnNo && btnNo->isVisible()) drawNeon(btnNo, irr::video::SColor(220, 239, 68, 68));
			}
			if(wOptions && wOptions->isVisible()) {
				drawNeon(wOptions, irr::video::SColor(220, 56, 189, 248));
				for(int i = 0; i < 5; ++i) {
					if(btnOption[i] && btnOption[i]->isVisible())
						drawNeon(btnOption[i], irr::video::SColor(200, 56, 189, 248));
				}
			}
			if(btnLeaveGame && btnLeaveGame->isVisible())
				drawNeon(btnLeaveGame, irr::video::SColor(220, 239, 68, 68));
			if(btnChainIgnore && btnChainIgnore->isVisible())
				drawNeon(btnChainIgnore, btnChainIgnore->isPressed() ? irr::video::SColor(220, 239, 68, 68) : irr::video::SColor(140, 100, 116, 139));
			if(btnChainAlways && btnChainAlways->isVisible())
				drawNeon(btnChainAlways, btnChainAlways->isPressed() ? irr::video::SColor(220, 251, 191, 36) : irr::video::SColor(140, 100, 116, 139));
			if(btnChainWhenAvail && btnChainWhenAvail->isVisible())
				drawNeon(btnChainWhenAvail, btnChainWhenAvail->isPressed() ? irr::video::SColor(220, 56, 189, 248) : irr::video::SColor(140, 100, 116, 139));
			if(btnShuffle && btnShuffle->isVisible())
				drawNeon(btnShuffle, irr::video::SColor(200, 56, 189, 248));
			if(btnCancelOrFinish && btnCancelOrFinish->isVisible())
				drawNeon(btnCancelOrFinish, irr::video::SColor(220, 251, 191, 36));

			bool duelModalActive = (wCardSelect && wCardSelect->isVisible())
				|| (wCardDisplay && wCardDisplay->isVisible())
				|| (wQuery && wQuery->isVisible())
				|| (wOptions && wOptions->isVisible()) || (wCmdMenu && wCmdMenu->isVisible()) || (wPosSelect && wPosSelect->isVisible()) || (wFTSelect && wFTSelect->isVisible()) || (wANAttribute && wANAttribute->isVisible()) || (wANCard && wANCard->isVisible()) || (wANNumber && wANNumber->isVisible()) || (wANRace && wANRace->isVisible());

			if(!duelModalActive) {
				irr::gui::IGUIButton* phaseBtns[] = { btnDP, btnSP, btnM1, btnBP, btnM2, btnEP };
				for(auto* pb : phaseBtns) {
					if(pb && pb->isVisible()) {
						if(pb->isEnabled())
							drawNeon(pb, irr::video::SColor(220, 251, 191, 36));
						else
							drawNeon(pb, irr::video::SColor(200, 56, 189, 248));
					}
				}
			}

			if(wCmdMenu && wCmdMenu->isVisible()) {
				irr::gui::IGUIButton* cmdBtns[] = {
					btnActivate, btnSummon, btnSPSummon, btnMSet, btnSSet, btnRepos, btnAttack, btnShowList, btnOperation, btnReset
				};
				for(auto* b : cmdBtns) {
					if(b && b->isVisible()) {
						drawNeon(b, irr::video::SColor(220, 56, 189, 248));
					}
				}
			}
		}
		EnableMaterial2D(false);
		if(cardimagetextureloading) {
			ShowCardInfo(showingcard);
		}
		if(signalFrame > 0) {
			uint32_t movetime = std::min(delta_time, signalFrame);
			signalFrame -= movetime;
			if(!signalFrame)
				frameSignal.Set();
		}
		if(waitFrame >= 0.0f) {
			waitFrame += (float)delta_time * 60.0f / 1000.0f;
			if((int)std::round(waitFrame) % 90 == 0) {
				stHintMsg->setText(gDataManager->GetSysString(1390).data());
			} else if((int)std::round(waitFrame) % 90 == 30) {
				stHintMsg->setText(gDataManager->GetSysString(1391).data());
			} else if((int)std::round(waitFrame) % 90 == 60) {
				stHintMsg->setText(gDataManager->GetSysString(1392).data());
			}
		}
		driver->endScene();
		gMutex.unlock();
		if(closeDuelWindow)
			CloseDuelWindow();
		if (DuelClient::try_needed) {
			DuelClient::try_needed = false;
			DuelClient::StartClient(DuelClient::temp_ip, DuelClient::temp_port, dInfo.secret.game_id, false);
		}
		{
			std::lock_guard<epro::mutex> lk(popupCheck);
			if(queued_msg.size()) {
				if(!dInfo.isInDuel && !is_building && isEcosystemVisible() && wConfirmPurchase && stConfirmPurchaseTitle && stConfirmPurchaseMsg) {
					pendingConfirmType = -1;
					pendingConfirmId = 0;
					stConfirmPurchaseTitle->setText(queued_caption.empty() ? L"AVISO" : queued_caption.data());
					stConfirmPurchaseMsg->setText(queued_msg.data());
					if(btnConfirmYes) btnConfirmYes->setText(L"Entendido");
					if(btnConfirmNo) btnConfirmNo->setVisible(false);
					wConfirmPurchase->setVisible(true);
					env->getRootGUIElement()->bringToFront(wConfirmPurchase);
				} else {
					env->addMessageBox(queued_caption.data(), queued_msg.data());
				}
				queued_msg.clear();
				queued_caption.clear();
			}
		}
		{
			std::lock_guard<epro::mutex> lk(progressStatusLock);
			if(progressStatus.newFile) {
				updateProgressText->setText(progressStatus.progressText.data());
				updateProgressTop->setVisible(!progressStatus.subProgressText.empty());
				updateSubprogressText->setText(progressStatus.subProgressText.data());
			}
			updateProgressTop->setProgress(progressStatus.progressTop);
			updateProgressBottom->setProgress(progressStatus.progressBottom);
		}
		discord.Check();
		if(discord.IsConnected() && !was_connected) {
			was_connected = true;
			env->setFocus(stACMessage);
			stACMessage->setText(gDataManager->GetSysString(1437).data());
			PopupElement(wACMessage, 30);
		} else if(!discord.IsConnected() && was_connected) {
			was_connected = false;
			env->setFocus(stACMessage);
			stACMessage->setText(gDataManager->GetSysString(1438).data());
			PopupElement(wACMessage, 30);
		}
		if(!wQuery->isVisible()) {
			if(!update_prompted && gClientUpdater->HasUpdate() && !(dInfo.isInDuel || dInfo.isInLobby || is_siding
				|| wRoomListPlaceholder->isVisible() || wLanWindow->isVisible()
				|| wCreateHost->isVisible() || wHostPrepare->isVisible())) {
				std::lock_guard<epro::mutex> lock(gMutex);
				menuHandler.prev_operation = ACTION_UPDATE_PROMPT;
				stQMessage->setText(epro::format(L"{}\n{}", gDataManager->GetSysString(1460), gDataManager->GetSysString(1461)).data());
				SetCentered(wQuery);
				PopupElement(wQuery);
				update_prompted = true;
			} else if (show_changelog) {
				show_changelog = false;
			}
			else if(needs_to_acknowledge_discord_host) {
				std::lock_guard<epro::mutex> lock(gMutex);
				menuHandler.prev_operation = ACTION_ACKNOWLEDGE_HOST;
				stQMessage->setText(epro::format(gDataManager->GetSysString(1468), dInfo.secret.host.address, dInfo.secret.host.port).data());
				SetCentered(wQuery);
				PopupElement(wQuery);
				needs_to_acknowledge_discord_host = false;
			}
#if EDOPRO_LINUX && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
			else if(gGameConfig->useWayland == 2) {
				std::lock_guard<epro::mutex> lock(gMutex);
				menuHandler.prev_operation = ACTION_TRY_WAYLAND;
				stQMessage->setText(L"Do you want to try the new native wayland backend?\nIf you're having issues after enabling it manually change the useWayland option in your system.conf file.");
				SetCentered(wQuery);
				PopupElement(wQuery);
				show_changelog = false;
			}
#endif
		}
#if EDOPRO_MACOS && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
		if(!wMessage->isVisible() && gGameConfig->useIntegratedGpu == 2) {
			std::lock_guard<epro::mutex> lock(gMutex);
			gGameConfig->useIntegratedGpu = 1;
			SaveConfig();
			stMessage->setText(L"The game is using the integrated gpu, if you want it to use the dedicated one change it from the settings.");
			PopupElement(wMessage);
		}
#endif
		if(!update_checked && gClientUpdater->UpdateDownloaded()) {
			if(gClientUpdater->UpdateFailed()) {
				update_checked = true;
				HideElement(updateWindow);
				stMessage->setText(gDataManager->GetSysString(1467).data());
				PopupElement(wMessage);
			} else {
				update_checked = true;
				gClientUpdater->StartUnzipper(Game::UpdateUnzipBar, mainGame);
			}
		}
#if EDOPRO_MACOS
		// Vsync is a lost cause on MacOS, emulate it by hadrcoding to 60 fps
		int fpsLimit = gGameConfig->vsync ? 60 / gGameConfig->vsync : gGameConfig->maxFPS;
		if(fpsLimit > 0) {
#else
		int fpsLimit = gGameConfig->maxFPS;
		if(gGameConfig->maxFPS > 0 && !gGameConfig->vsync) {
#endif
			int64_t delta = std::round(fps * (1000.0f / fpsLimit) - cur_time);
			if(delta > 0) {
				int64_t t = timer->getRealTime();
				while((timer->getRealTime() - t) < delta) {
					epro::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			}
		}
		while(cur_time >= 1000) {
			fpsCounter->setText(epro::format(gDataManager->GetSysString(1444), fps).data());
			fps = 0;
			cur_time -= 1000;
			if(dInfo.time_player == 0 || dInfo.time_player == 1)
				if(dInfo.time_left[dInfo.time_player])
					dInfo.time_left[dInfo.time_player]--;
		}
		if(gGameConfig->maxFPS != -1)
			epro::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	discord.UpdatePresence(DiscordWrapper::TERMINATE);
	{
		std::lock_guard<epro::mutex> lk(gMutex);
		replaySignal.SetNoWait(true);
		actionSignal.SetNoWait(true);
		closeDoneSignal.SetNoWait(true);
		frameSignal.SetNoWait(true);
	}
	DuelClient::StopClient(true);
	//This is set again as waitable in the above call
	frameSignal.SetNoWait(true);
	SingleMode::StopPlay(true);
	ReplayMode::StopReplay(true);
	ClearTextures();
	if(isLoggedIn && !sessionToken.empty()) {
		CallSessionApi("/api/auth/logout", sessionToken, "{}");
	}
	SaveConfig();
#ifdef YGOPRO_BUILD_DLL
	UnloadCore(ocgcore);
#endif //YGOPRO_BUILD_DLL
#ifdef _WIN32
	AniRemoveInputShield();
#endif
	//device->drop();
	return restart;
}
bool Game::ApplySkin(const epro::path_string& skinname, bool reload, bool firstrun) {
	static epro::path_string prev_skin = EPRO_TEXT("");
	bool applied = true;
	auto reapply_colors = [&] () {
		wCardImg->setDrawBackground(false);
		wCardImg->setDrawBorder(false);
		stInfo->setOverrideColor(skin::CARDINFO_TYPES_COLOR_VAL);
		stDataInfo->setOverrideColor(skin::CARDINFO_STATS_COLOR_VAL);
		stSetName->setOverrideColor(skin::CARDINFO_ARCHETYPE_TEXT_COLOR_VAL);
		stPasscodeScope->setOverrideColor(skin::CARDINFO_PASSCODE_SCOPE_TEXT_COLOR_VAL);
		stACMessage->setBackgroundColor(skin::DUELFIELD_ANNOUNCE_TEXT_BACKGROUND_COLOR_VAL);
		auto tmp_color = skin::DUELFIELD_ANNOUNCE_TEXT_COLOR_VAL;
		if(tmp_color != 0) {
			stACMessage->setOverrideColor(tmp_color);
		} else {
			stACMessage->enableOverrideColor(false);
		}
		stHintMsg->setBackgroundColor(skin::DUELFIELD_TOOLTIP_TEXT_BACKGROUND_COLOR_VAL);
		tmp_color = skin::DUELFIELD_TOOLTIP_TEXT_COLOR_VAL;
		if(tmp_color != 0) {
			stHintMsg->setOverrideColor(tmp_color);
		} else {
			stHintMsg->enableOverrideColor(false);
		}
		stTip->setBackgroundColor(skin::DUELFIELD_TOOLTIP_TEXT_BACKGROUND_COLOR_VAL);
		tmp_color = skin::DUELFIELD_TOOLTIP_TEXT_COLOR_VAL;
		if(tmp_color != 0)
			stTip->setOverrideColor(tmp_color);
		stCardListTip->setBackgroundColor(skin::DUELFIELD_TOOLTIP_TEXT_BACKGROUND_COLOR_VAL);
		if(tmp_color != 0)
			stCardListTip->setOverrideColor(tmp_color);
		stCardListTip->setTextAlignment(irr::gui::EGUIA_CENTER, irr::gui::EGUIA_CENTER);
		auto roomlistcolor = skin::ROOMLIST_TEXTS_COLOR_VAL;
		stVersus->setOverrideColor(roomlistcolor);
		stBestof->setOverrideColor(roomlistcolor);
		ebRoomNameText->setOverrideColor(roomlistcolor);
		((irr::gui::CGUICustomCheckBox*)chkShowPassword)->setColor(roomlistcolor);
		((irr::gui::CGUICustomCheckBox*)chkShowActiveRooms)->setColor(roomlistcolor);
		fpsCounter->setOverrideColor(skin::FPS_TEXT_COLOR_VAL);
		for(auto& repo : repoInfoGui) {
			repo.second.progress1->setColors(skin::PROGRESSBAR_FILL_COLOR_VAL, skin::PROGRESSBAR_EMPTY_COLOR_VAL);
			repo.second.progress2->setColors(skin::PROGRESSBAR_FILL_COLOR_VAL, skin::PROGRESSBAR_EMPTY_COLOR_VAL);
		}
		updateProgressTop->setColors(skin::PROGRESSBAR_FILL_COLOR_VAL, skin::PROGRESSBAR_EMPTY_COLOR_VAL);
		updateProgressBottom->setColors(skin::PROGRESSBAR_FILL_COLOR_VAL, skin::PROGRESSBAR_EMPTY_COLOR_VAL);
		btnPSAD->setImage(imageManager.tCover[0]);
		btnPSDD->setImage(imageManager.tCover[0]);
		btnSettings->setImage(imageManager.tSettings);
		btnHand[0]->setImage(imageManager.tHand[0]);
		btnHand[1]->setImage(imageManager.tHand[1]);
		btnHand[2]->setImage(imageManager.tHand[2]);
	};
	if(!skinSystem || ((skinname == prev_skin || (reload && prev_skin == EPRO_TEXT(""))) && !firstrun))
		return false;
	if(!reload)
		prev_skin = skinname;
	if(prev_skin == NoSkinLabel()) {
		auto skin = env->createSkin(irr::gui::EGST_WINDOWS_METALLIC);
		env->setSkin(skin);
		skin->drop();
		skin::ResetDefaults();
		imageManager.ResetTextures();
	} else {
		if(skinSystem->applySkin(prev_skin.data())) {
#define CLR(val1,val2,val3,val4) irr::video::SColor(val1,val2,val3,val4)
#define DECLR(what,val) skin::what##_VAL = skinSystem->getCustomColor(skin::what,val);
#include "custom_skin_enum.inl"
#undef DECLR
#undef CLR
			imageManager.ChangeTextures(epro::format(EPRO_TEXT("./skin/{}/textures/"), prev_skin));
		} else {
			if(firstrun)
				return false;
			applied = false;
			auto skin = env->createSkin(irr::gui::EGST_WINDOWS_METALLIC);
			env->setSkin(skin);
			skin->drop();
			skin::ResetDefaults();
			imageManager.ResetTextures();
		}
	}
	auto skin = env->getSkin();
	skin->setFont(guiFont);
#define SKIN_SCALE(elem)skin->setSize(elem, Scale(skin->getSize(elem)));
	skin->setSize(irr::gui::EGDS_SCROLLBAR_SIZE, Scale(20));
	SKIN_SCALE(irr::gui::EGDS_MENU_HEIGHT)
	SKIN_SCALE(irr::gui::EGDS_WINDOW_BUTTON_WIDTH)
	SKIN_SCALE(irr::gui::EGDS_CHECK_BOX_WIDTH)
	SKIN_SCALE(irr::gui::EGDS_BUTTON_WIDTH)
	SKIN_SCALE(irr::gui::EGDS_BUTTON_HEIGHT)
	SKIN_SCALE(irr::gui::EGDS_TITLEBARTEXT_DISTANCE_X)
	SKIN_SCALE(irr::gui::EGDS_TITLEBARTEXT_DISTANCE_Y)
	SKIN_SCALE(irr::gui::EGDS_TEXT_DISTANCE_X)
	SKIN_SCALE(irr::gui::EGDS_TEXT_DISTANCE_Y)
	SKIN_SCALE(irr::gui::EGDS_MESSAGE_BOX_GAP_SPACE)
#undef SKIN_SCALE
	skin->setColor(irr::gui::EGDC_SCROLLBAR, irr::video::SColor(240, 15, 23, 42));
	skin->setColor(irr::gui::EGDC_3D_FACE, irr::video::SColor(240, 15, 23, 42));
	skin->setColor(irr::gui::EGDC_3D_DARK_SHADOW, irr::video::SColor(255, 10, 15, 26));
	skin->setColor(irr::gui::EGDC_3D_SHADOW, irr::video::SColor(255, 30, 41, 59));
	if(wInfos) {
		wInfos->setTabHeight(skin->getSize(irr::gui::EGDS_BUTTON_HEIGHT) + Scale(2));
		wInfos->setTabVerticalAlignment(irr::gui::EGUIA_UPPERLEFT);
	}
	if(prev_skin == NoSkinLabel()){
		for (int i = 0; i < irr::gui::EGDC_COUNT; ++i) {
			irr::video::SColor col = skin->getColor((irr::gui::EGUI_DEFAULT_COLOR)i);
			col.setAlpha(224);
			skin->setColor((irr::gui::EGUI_DEFAULT_COLOR)i, col);
		}
	}
	if(!firstrun)
		reapply_colors();
	if(wAbout)
		wAbout->setRelativePosition(irr::core::recti(0, 0, std::min(Scale(450), stAbout->getTextWidth() + Scale(20)), std::min(stAbout->getTextHeight() + Scale(40), Scale(700))));
	if(dpi_scale > 1.5f) {
		auto* sprite_texture = imageManager.GetCheckboxScaledTexture(dpi_scale);
		if(sprite_texture) {
			auto* sprites = skin->getSpriteBank();
			auto sprite_id = sprites->addTextureAsSprite(sprite_texture);
			if(sprite_id != -1)
				skin->setIcon(irr::gui::EGDI_CHECK_BOX_CHECKED, sprite_id);
		}
	}
	return applied;
}
bool Game::LoadUnlimitedDeckFromServer() {
	unlimitedDeck = Deck{};
	hasUnlimitedDeck = false;
	if(!isLoggedIn || sessionToken.empty()) return false;
	auto resp = CallSessionApi("/api/unlimited/deck", sessionToken, "");
	if(!resp.contains("success") || !resp["success"].is_boolean() || !resp["success"].get<bool>())
		return false;
	Deck tmp;
	auto addSec = [&](const char* key, decltype(tmp.main)& dst) {
		if(resp.contains(key) && resp[key].is_array()) {
			for(const auto& item : resp[key]) {
				uint32_t code = item.is_number() ? item.get<uint32_t>() : 0;
				if(auto* cd = gDataManager->GetCardData(code)) dst.push_back(cd);
			}
		}
	};
	addSec("main", tmp.main);
	addSec("extra", tmp.extra);
	addSec("side", tmp.side);
	unlimitedDeck = std::move(tmp);
	hasUnlimitedDeck = (unlimitedDeck.main.size() >= 40);
	std::string nm = SafeJsonStr(resp, "nombreDeck", "");
	if(!nm.empty()) unlimitedDeckName = BufferIO::DecodeUTF8(nm);
	return true;
}

bool Game::SaveUnlimitedDeckToServer(const Deck& dk, std::wstring& errOut) {
	if(!isLoggedIn || sessionToken.empty()) { errOut = L"No hay sesi\u00F3n activa."; return false; }
	nlohmann::json body;
	body["nombreDeck"] = BufferIO::EncodeUTF8(unlimitedDeckName);
	body["main"] = nlohmann::json::array();
	body["extra"] = nlohmann::json::array();
	body["side"] = nlohmann::json::array();
	for(const auto* c : dk.main) if(c) body["main"].push_back(c->code);
	for(const auto* c : dk.extra) if(c) body["extra"].push_back(c->code);
	for(const auto* c : dk.side) if(c) body["side"].push_back(c->code);
	auto resp = CallSessionApi("/api/unlimited/deck", sessionToken, body.dump());
	if(resp.contains("success") && resp["success"].is_boolean() && resp["success"].get<bool>()) {
		unlimitedDeck = dk;
		hasUnlimitedDeck = (dk.main.size() >= 40);
		return true;
	}
	errOut = BufferIO::DecodeUTF8(SafeJsonStr(resp, "error", "Error al guardar Deck Sin L\u00EDmite."));
	return false;
}

void Game::OpenUnlimitedDeckEditor() {
	if(!dueloSinLimiteActivo) {
		PopupMessage(L"El modo Duelo Sin L\u00EDmite est\u00E1 desactivado temporalmente.");
		return;
	}
	currentRoomIsSinLimite = false;
	isUnlimitedDeckMode = true;
	LoadUnlimitedDeckFromServer();
	HideAllEcosystemScreens();
	ShowTopNavBar(false);
	HideElement(wMainMenu);
	deckBuilder.Initialize();
	deckBuilder.StartFilter(true);
}

void Game::RefreshDeck(irr::gui::IGUIComboBox* cbDeck) {
	if(cbDeck == cbDeckSelect && currentRoomIsSinLimite) {
		cbDeck->clear();
		cbDeck->addItem(unlimitedDeckName.c_str());
		cbDeck->setSelected(0);
		return;
	}
	cbDeck->clear();
	if(isLoggedIn) {
		std::lock_guard<epro::mutex> lk(inventoryMutex);
		for(const auto& slot : userDeckSlots) {
			cbDeck->addItem(slot.name.c_str());
		}
	} else {
		for(auto& file : Utils::FindFiles(EPRO_TEXT("./deck/"), { EPRO_TEXT("ydk") })) {
			file.erase(file.size() - 4);
			cbDeck->addItem(Utils::ToUnicodeIfNeeded(file).data());
		}
	}
	std::wstring preferred = (isLoggedIn && !activeUserDeckName.empty()) ? activeUserDeckName : gGameConfig->lastdeck;
	for(irr::u32 i = 0; i < cbDeck->getItemCount(); ++i) {
		if(preferred == cbDeck->getItem(i)) {
			cbDeck->setSelected(static_cast<irr::s32>(i));
			break;
		}
	}
}
void Game::RefreshLFLists() {
	cbHostLFList->clear();
	cbHostLFList->setSelected(0);
	cbDBLFList->clear();
	cbDBLFList->setSelected(0);
	auto prevFilter = std::max(0, cbFilterBanlist->getSelected());
	cbFilterBanlist->clear();
	cbFilterBanlist->addItem(epro::format(L"[{}]", gDataManager->GetSysString(1226)).data());
	for (auto &list : gdeckManager->_lfList) {
		auto hostIndex = cbHostLFList->addItem(list.listName.data(), list.hash);
		auto deckIndex = cbDBLFList->addItem(list.listName.data(), list.hash);
		cbFilterBanlist->addItem(list.listName.data(), list.hash);
		if (gGameConfig->lastlflist == list.hash) {
			cbHostLFList->setSelected(hostIndex);
			cbDBLFList->setSelected(deckIndex);
		}
	}
		for(irr::u32 i = 0; i < cbHostLFList->getItemCount(); ++i) {
		std::wstring nm(cbHostLFList->getItem(i));
		if(nm.find(L"2026.10") != std::wstring::npos && nm.find(L"TCG") != std::wstring::npos) {
			cbHostLFList->setSelected((irr::s32)i);
			cbDBLFList->setSelected((irr::s32)i);
			break;
		}
	}
	cbHostLFList->setEnabled(false);
	cbDBLFList->setEnabled(false);
	deckBuilder.filterList = &gdeckManager->_lfList[cbDBLFList->getSelected()];
	cbFilterBanlist->setSelected(prevFilter);
}
void Game::RefreshAiDecks() {
	gBot.bots.clear();
	FileStream windbots{ EPRO_TEXT("./WindBot/bots.json"), FileStream::in };
	if (windbots.good()) {
		nlohmann::json j;
		try {
			windbots >> j;
		}
		catch(const std::exception& e) {
			ErrorLog("Failed to load WindBot Ignite config json: {}", e.what());
		}
		if(j.is_array()) {
#if EDOPRO_LINUX || EDOPRO_MACOS
			{
				auto it = gGameConfig->user_configs.find("posixPathExtension");
				if(it != gGameConfig->user_configs.end() && it->is_string()) {
					WindBot::executablePath = it->get<epro::path_string>();
				} else if((it = gGameConfig->configs.find("posixPathExtension")) != gGameConfig->configs.end()
						  && it->is_string()) {
					WindBot::executablePath = it->get<epro::path_string>();
				}
			}
#endif
			WindBot generic_engine_bot;
			for(auto& obj : j) {
				try {
					WindBot bot;
					bot.name = BufferIO::DecodeUTF8(obj.at("name").get_ref<std::string&>());
					bot.deck = BufferIO::DecodeUTF8(obj.at("deck").get_ref<std::string&>());
					bot.deckfile = epro::format(L"AI_{}", bot.deck);
					bot.difficulty = obj.at("difficulty").get<int>();
					for(auto& masterRule : obj.at("masterRules")) {
						if(masterRule.is_number()) {
							bot.masterRules.insert(masterRule.get<int>());
						}
					}
					bool is_generic_engine = bot.deck == L"Lucky";
					if(is_generic_engine)
						generic_engine_bot = bot;
					else
						gBot.bots.push_back(std::move(bot));
				}
				catch(const std::exception& e) {
					ErrorLog("Failed to parse WindBot Ignite config json entry: {}", e.what());
				}
			}
			if(generic_engine_bot.deck.size()) {
				gBot.bots.push_back(std::move(generic_engine_bot));
				gBot.genericEngine = &gBot.bots.back();
			}
		}
	} else {
		ErrorLog("Failed to open WindBot Ignite config json!");
	}
}
void Game::RefreshReplay() {
	lstReplayList->resetPath();
	replayEntries.clear();
	int count = (int)lstReplayList->getItemCount();
	for(int i = 0; i < count; ++i) {
		const wchar_t* item = lstReplayList->getListItem(i, false);
		if(!item) continue;
		std::wstring fname(item);
		if(fname == L"..") continue;
		ReplayRowData row{};
		row.listIndex = i;
		row.fileName = fname;
		row.isDir = lstReplayList->isDirectory(i);
		if(row.isDir) {
			row.playable = true;
			row.dateStr = L"Carpeta";
			row.playerStr = L"-";
			row.rivalStr = L"-";
			row.turnsStr = L"-";
			row.resultStr = L"Carpeta de repeticiones";
		} else {
			Replay rep;
			const auto path = Utils::ToPathString(lstReplayList->getListItem(i, true));
			if(rep.OpenReplay(path)) {
				row.playable = rep.CanBePlayedInStreamedMode() || (rep.CanBePlayedInOldMode() && coreloaded);
				time_t curtime = rep.pheader.base.timestamp;
				wchar_t tbuf[32]{};
				if(std::tm* tm_info = std::localtime(&curtime))
					std::wcsftime(tbuf, 32, L"%Y/%m/%d %H:%M:%S", tm_info);
				row.dateStr = tbuf;
				const auto& names = rep.GetPlayerNames();
				int p0 = rep.GetPlayersCount(0);
				int p1 = rep.GetPlayersCount(1);
				std::wstring team0, team1;
				for(int k = 0; k < p0 && k < (int)names.size(); ++k) {
					if(!team0.empty()) team0 += L", ";
					team0 += names[k];
				}
				for(int k = 0; k < p1 && (p0 + k) < (int)names.size(); ++k) {
					if(!team1.empty()) team1 += L", ";
					team1 += names[p0 + k];
				}
				row.playerStr = team0.empty() ? L"Jugador" : team0;
				row.rivalStr = team1.empty() ? L"Rival" : team1;
				int turns = rep.GetTurnsCount();
				row.turnsStr = turns > 0 ? epro::format(L"{} turnos", turns) : L"No disponible";
				int winner = -1;
				for(const auto& pkt : rep.packets_stream) {
					if(pkt.message == 5 /* MSG_WIN */ && !pkt.buffer.empty()) {
						winner = (int)pkt.buffer[0];
					}
				}
				if(winner == 0)
					row.resultStr = epro::format(L"Victoria de {}", row.playerStr);
				else if(winner == 1)
					row.resultStr = epro::format(L"Victoria de {}", row.rivalStr);
				else if(winner == 2)
					row.resultStr = L"Empate";
				else
					row.resultStr = L"Duelo guardado";
			} else {
				row.playable = false;
				row.dateStr = L"-";
				row.playerStr = L"-";
				row.rivalStr = L"-";
				row.turnsStr = L"-";
				row.resultStr = L"Archivo no legible";
			}
		}
		replayEntries.push_back(std::move(row));
	}
	replayPage = 0;
	selectedReplayIdx = replayEntries.empty() ? -1 : 0;
	UpdateReplayPageUI();
	SelectReplayRow(selectedReplayIdx);
}
void Game::UpdateReplayPageUI() {
	int total = (int)replayEntries.size();
	int totalPages = std::max(1, (total + 9) / 10);
	if(replayPage < 0) replayPage = 0;
	if(replayPage >= totalPages) replayPage = totalPages - 1;
	int start = replayPage * 10;
	for(int r = 0; r < 10; ++r) {
		int idx = start + r;
		if(idx < total) {
			const auto& row = replayEntries[idx];
			if(stReplayRowNum[r]) { stReplayRowNum[r]->setText(epro::format(L"#{}", idx + 1).c_str()); stReplayRowNum[r]->setVisible(true); }
			if(stReplayRowName[r]) {
				std::wstring disp = row.isDir ? (L"[Carpeta] " + row.fileName) : epro::format(L"{} vs {}", row.playerStr, row.rivalStr);
				stReplayRowName[r]->setText(disp.c_str());
				stReplayRowName[r]->setOverrideColor(idx == selectedReplayIdx ? irr::video::SColor(255, 251, 191, 36) : irr::video::SColor(255, 248, 250, 252));
				stReplayRowName[r]->setVisible(true);
			}
			if(stReplayRowDate[r]) { stReplayRowDate[r]->setText(row.dateStr.c_str()); stReplayRowDate[r]->setVisible(true); }
			if(btnReplayRowSelect[r]) {
				btnReplayRowSelect[r]->setText(L"");
				btnReplayRowSelect[r]->setVisible(true);
			}
		} else {
			if(stReplayRowNum[r]) stReplayRowNum[r]->setVisible(false);
			if(stReplayRowName[r]) stReplayRowName[r]->setVisible(false);
			if(stReplayRowDate[r]) stReplayRowDate[r]->setVisible(false);
			if(btnReplayRowSelect[r]) btnReplayRowSelect[r]->setVisible(false);
		}
	}
	if(stReplayPage) stReplayPage->setText(epro::format(L"P\u00E1gina {} / {}", replayPage + 1, totalPages).c_str());
	if(btnReplayPrev) btnReplayPrev->setEnabled(replayPage > 0);
	if(btnReplayNext) btnReplayNext->setEnabled(replayPage + 1 < totalPages);
}
void Game::SelectReplayRow(int absIdx) {
	if(absIdx < 0 || absIdx >= (int)replayEntries.size()) {
		selectedReplayIdx = -1;
		if(stRepDetFile) stRepDetFile->setText(L"Selecciona una repetici\u00F3n de la tabla");
		if(stRepDetDate) stRepDetDate->setText(L"");
		if(stRepDetPlayer) stRepDetPlayer->setText(L"");
		if(stRepDetRival) stRepDetRival->setText(L"");
		if(stRepDetTurns) stRepDetTurns->setText(L"");
		if(stRepDetResult) stRepDetResult->setText(L"");
		if(btnLoadReplay) btnLoadReplay->setEnabled(false);
		if(btnRenameReplay) btnRenameReplay->setEnabled(false);
		if(btnDeleteReplay) btnDeleteReplay->setEnabled(false);
		UpdateReplayPageUI();
		return;
	}
	selectedReplayIdx = absIdx;
	const auto& row = replayEntries[absIdx];
	if(lstReplayList) lstReplayList->setSelected(row.listIndex);
	if(stRepDetFile) stRepDetFile->setText(epro::format(L"Archivo: {}", row.fileName).c_str());
	if(stRepDetDate) stRepDetDate->setText(epro::format(L"Fecha y hora: {}", row.dateStr).c_str());
	if(stRepDetPlayer) stRepDetPlayer->setText(epro::format(L"Jugador: {}", row.playerStr).c_str());
	if(stRepDetRival) stRepDetRival->setText(epro::format(L"Rival: {}", row.rivalStr).c_str());
	if(stRepDetTurns) stRepDetTurns->setText(epro::format(L"Turnos: {}", row.turnsStr).c_str());
	if(stRepDetResult) stRepDetResult->setText(epro::format(L"Resultado: {}", row.resultStr).c_str());
	if(btnLoadReplay) {
		btnLoadReplay->setText(row.isDir ? gDataManager->GetSysString(1359).data() : gDataManager->GetSysString(1348).data());
		btnLoadReplay->setEnabled(row.playable);
	}
	if(btnRenameReplay) btnRenameReplay->setEnabled(!row.isDir);
	if(btnDeleteReplay) btnDeleteReplay->setEnabled(!row.isDir);
	UpdateReplayPageUI();
}
void Game::RefreshSingleplay() {
	lstSinglePlayList->resetPath();
}
template<typename T>
inline void TrySaveInt(T& dest, const irr::gui::IGUIElement* src) {
	try {
		dest = static_cast<T>(std::stoul(src->getText()));
	}
	catch (...) {}
}
void Game::SaveConfig() {
	gGameConfig->nickname = ebNickName->getText();
	gGameConfig->lastallowedcards = cbRule->getSelected();
	gGameConfig->lastDuelParam = duel_param;
	gGameConfig->lastExtraRules = extra_rules;
	gGameConfig->lastDuelForbidden = forbiddentypes;
	TrySaveInt(gGameConfig->timeLimit, ebTimeLimit);
	TrySaveInt(gGameConfig->team1count, ebTeam1);
	TrySaveInt(gGameConfig->team2count, ebTeam2);
	TrySaveInt(gGameConfig->bestOf, ebBestOf);
	TrySaveInt(gGameConfig->startLP, ebStartLP);
	TrySaveInt(gGameConfig->startHand, ebStartHand);
	TrySaveInt(gGameConfig->drawCount, ebDrawCount);
	TrySaveInt(gGameConfig->minMainDeckSize, ebMainMin);
	TrySaveInt(gGameConfig->maxMainDeckSize, ebMainMax);
	TrySaveInt(gGameConfig->minExtraDeckSize, ebExtraMin);
	TrySaveInt(gGameConfig->maxExtraDeckSize, ebExtraMax);
	TrySaveInt(gGameConfig->minSideDeckSize, ebSideMin);
	TrySaveInt(gGameConfig->maxSideDeckSize, ebSideMax);
	TrySaveInt(gGameConfig->antialias, gSettings.ebAntiAlias);
	gGameConfig->showConsole = gSettings.chkShowConsole->isChecked();
	gGameConfig->relayDuel = btnRelayMode->isPressed();
	gGameConfig->noCheckDeckContent = chkNoCheckDeckContent->isChecked();
	gGameConfig->noCheckDeckSize = chkNoCheckDeckSize->isChecked();
	gGameConfig->noShuffleDeck = chkNoShuffleDeck->isChecked();
	gGameConfig->botThrowRock = gBot.chkThrowRock->isChecked();
	gGameConfig->botMute = gBot.chkMute->isChecked();
	auto lastServerIndex = serverChoice->getSelected();
	if(lastServerIndex >= 0)
		gGameConfig->lastServer = serverChoice->getItem(lastServerIndex);
	gGameConfig->chkMAutoPos = gSettings.chkMAutoPos->isChecked();
	gGameConfig->chkSTAutoPos = gSettings.chkSTAutoPos->isChecked();
	gGameConfig->chkRandomPos = gSettings.chkRandomPos->isChecked();
	gGameConfig->chkAutoChain = gSettings.chkAutoChainOrder->isChecked();
	gGameConfig->chkWaitChain = gSettings.chkNoChainDelay->isChecked();
	gGameConfig->chkAutoRPS = gSettings.chkAutoRPS->isChecked();
	gGameConfig->chkIgnore1 = gSettings.chkIgnoreOpponents->isChecked();
	gGameConfig->chkIgnore2 = gSettings.chkIgnoreSpectators->isChecked();
	gGameConfig->chkHideHintButton = gSettings.chkHideChainButtons->isChecked();
	gGameConfig->chkAnime = chkAnime->isChecked();
#ifdef UPDATE_URL
	gGameConfig->noClientUpdates = gSettings.chkUpdates->isChecked();
#endif
	TrySaveInt(gGameConfig->maxImagesPerFrame, gSettings.ebMaxImagesPerFrame);
	TrySaveInt(gGameConfig->imageLoadThreads, gSettings.ebImageLoadThreads);
	TrySaveInt(gGameConfig->imageDownloadThreads, gSettings.ebImageDownloadThreads);
#if EDOPRO_MACOS && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
	gGameConfig->useIntegratedGpu = gSettings.chkIntegratedGPU->isChecked();
#endif
	gGameConfig->driver_type = static_cast<irr::video::E_DRIVER_TYPE>(gSettings.cbVideoDriver->getItemData(gSettings.cbVideoDriver->getSelected()));
	if constexpr(SoundManager::HasMultipleBackends()) {
		gGameConfig->sound_backend = static_cast<SoundManager::BACKEND>(gSettings.cbAudioBackend->getItemData(gSettings.cbAudioBackend->getSelected()));
	}
#if EDOPRO_ANDROID
	if(gGameConfig->Save(epro::format("{}/system.conf", porting::internal_storage))) {
		Utils::FileCopy(epro::format("{}/system.conf", porting::internal_storage), EPRO_TEXT("./config/system.conf"));
		return;
	}
#endif
	gGameConfig->Save(EPRO_TEXT("./config/system.conf"));
}
Game::RepoGui* Game::AddGithubRepositoryStatusWindow(const GitRepo* repo) {
	std::wstring name = BufferIO::DecodeUTF8(repo->repo_name);
	auto a = env->addWindow(Scale(0, 0, 470, 55), false, L"", mRepositoriesInfo);
	a->getCloseButton()->setVisible(false);
	a->setDraggable(false);
	a->setDrawTitlebar(false);
	a->setDrawBackground(false);
	env->addStaticText(name.data(), Scale(5, 5, 90 + 295, 20 + 5), false, false, a);
	auto& grepo = repoInfoGui[repo->repo_path];
	grepo.progress1 = new IProgressBar(env, Scale(5, 20 + 15, 170 + 295, 20 + 30), -1, a);
	grepo.progress1->addBorder(1);
	grepo.progress1->setColors(skin::PROGRESSBAR_FILL_COLOR_VAL, skin::PROGRESSBAR_EMPTY_COLOR_VAL);
	grepo.progress1->drop();
	((irr::gui::CGUICustomContextMenu*)mRepositoriesInfo)->addItem(a, -1);
	grepo.history_button1 = env->addButton(Scale(90 + 295, 0, 170 + 295, 20 + 5), a, BUTTON_REPO_CHANGELOG, gDataManager->GetSysString(1443).data());
	defaultStrings.emplace_back(grepo.history_button1, 1443);
	grepo.history_button1->setEnabled(repo->ready);

	auto b = env->addWindow(Scale(0, 0, 10000, 55), false, L"", tabRepositories);
	b->getCloseButton()->setVisible(false);
	b->setDraggable(false);
	b->setDrawTitlebar(false);
	b->setDrawBackground(false);
	env->addStaticText(name.data(), Scale(5, 5, 300, 20 + 5), false, false, b);
	grepo.progress2 = new IProgressBar(env, Scale(5, 20 + 15, 300 - 5, 20 + 30), -1, b);
	grepo.progress2->addBorder(1);
	grepo.progress2->setColors(skin::PROGRESSBAR_FILL_COLOR_VAL, skin::PROGRESSBAR_EMPTY_COLOR_VAL);
	grepo.progress2->drop();
	((irr::gui::CGUICustomContextMenu*)mTabRepositories)->addItem(b, -1);
	grepo.history_button2 = env->addButton(Scale(200, 5, 300 - 5, 20 + 10), b, BUTTON_REPO_CHANGELOG, gDataManager->GetSysString(1443).data());
	defaultStrings.emplace_back(grepo.history_button2, 1443);
	grepo.history_button2->setEnabled(repo->ready);
	return &grepo;
}
void Game::LoadGithubRepositories() {
	bool update_ready = true;
	for(const auto& repo : gRepoManager->GetAllRepos()) {
		auto grepo = AddGithubRepositoryStatusWindow(repo);
		if(repo->ready && update_ready) {
			UpdateRepoInfo(repo, grepo);
			if(repo->is_language) {
				auto lang = Utils::ToPathString(repo->language);
				const auto find_pred = [&lang](const locale_entry_t& locale) {
					return locale.first == lang;
				};
				const auto it = std::find_if(locales.begin(), locales.end(), find_pred);
				if(it != locales.end())
					it->second.push_back(Utils::ToPathString(repo->data_path));
			}
		} else {
			update_ready = false;
		}
	}
	if(gRepoManager->IsReadOnly())
		ParseGithubRepositories(gRepoManager->GetReadyRepos());
}
void Game::ParseGithubRepositories(const std::vector<const GitRepo*>& repos) {
	if(repos.empty())
		return;
	bool refresh_db = false;
	for(auto& repo : repos) {
		auto grepo = &repoInfoGui[repo->repo_path];
		UpdateRepoInfo(repo, grepo);
		auto data_path = Utils::ToPathString(repo->data_path);
		auto files = Utils::FindFiles(data_path, { EPRO_TEXT("cdb") }, 0);
		if(!repo->is_language) {
			for(auto& file : files) {
				const auto db_path = data_path + file;
				if(gDataManager->LoadDB(db_path)) {
					WindBot::AddDatabase(db_path);
					refresh_db = true;
				}
			}
			gDataManager->LoadStrings(data_path + EPRO_TEXT("strings.conf"));
			refresh_db = gDataManager->LoadIdsMapping(data_path + EPRO_TEXT("mappings.json")) || refresh_db;
		} else {
			if(Utils::ToUTF8IfNeeded(gGameConfig->locale) == repo->language) {
				for(auto& file : files)
					refresh_db = gDataManager->LoadLocaleDB(data_path + file) || refresh_db;
				gDataManager->LoadLocaleStrings(data_path + EPRO_TEXT("strings.conf"));
			}
			auto langpath = Utils::ToPathString(repo->language);
			auto lang = Utils::ToUpperNoAccents(langpath);
			auto it = std::find_if(locales.begin(), locales.end(),
								   [&lang](const auto& locale) {
									   return Utils::ToUpperNoAccents(locale.first) == lang;
								   });
			if(it != locales.end()) {
				it->second.push_back(std::move(data_path));
			} else {
				Utils::MakeDirectory(EPRO_TEXT("./config/languages/") + langpath);
				locales.emplace_back(std::move(langpath), std::vector<epro::path_string>{ std::move(data_path) });
				gSettings.cbCurrentLocale->addItem(BufferIO::DecodeUTF8(repo->language).data());
			}
		}
	}
	if(refresh_db && is_building) {
		if(!is_siding)
			deckBuilder.RefreshCurrentDeck();
		if(deckBuilder.results.size())
			deckBuilder.StartFilter(true);
	}
	if(gRepoManager->GetUpdatingReposNumber() == 0) {
		gdeckManager->StopDummyLoading();
		ReloadElementsStrings();
	}
}
void Game::UpdateRepoInfo(const GitRepo* repo, RepoGui* grepo) {
	if(repo->history.error.size()) {
		ErrorLog("The repo {} couldn't be cloned", repo->url);
		ErrorLog("Error: {}", repo->history.error);
		grepo->history_button1->setText(gDataManager->GetSysString(1434).data());
		defaultStrings.emplace_back(grepo->history_button1, 1434);
		grepo->history_button1->setEnabled(true);
		grepo->history_button2->setText(gDataManager->GetSysString(1434).data());
		defaultStrings.emplace_back(grepo->history_button2, 1434);
		grepo->history_button2->setEnabled(true);
		auto error_string = repo->not_git_repo ? epro::format(gDataManager->GetSysString(1452), BufferIO::DecodeUTF8(repo->repo_path)) :
															  epro::format(gDataManager->GetSysString(1435), BufferIO::DecodeUTF8(repo->url));
		grepo->commit_history_full = epro::format(L"{}\n{}",
												  error_string,
												  epro::format(gDataManager->GetSysString(1436), BufferIO::DecodeUTF8(repo->history.error))
		);
		grepo->commit_history_partial = grepo->commit_history_full;
		return;
	}
	auto get_text = [](const std::vector<std::string>& history) {
		std::string text;
		std::for_each(history.begin(), history.end(), [&text](const std::string& n) { if(n.size()) { text.append(n).append(2, '\n'); }});
		if(text.size())
			text.erase(text.size() - 2, 2);
		return BufferIO::DecodeUTF8(text);
	};
	grepo->commit_history_full = get_text(repo->history.full_history);
	if(repo->history.partial_history.size()) {
		if(repo->history.partial_history.front() == repo->history.full_history.front() && repo->history.partial_history.back() == repo->history.full_history.back()) {
			grepo->commit_history_partial = grepo->commit_history_full;
		} else {
			grepo->commit_history_partial = get_text(repo->history.partial_history);
		}
	} else {
		if(repo->history.warning.size()) {
			grepo->history_button1->setText(gDataManager->GetSysString(1448).data());
			defaultStrings.emplace_back(grepo->history_button1, 1448);
			grepo->history_button2->setText(gDataManager->GetSysString(1448).data());
			defaultStrings.emplace_back(grepo->history_button2, 1448);
			grepo->commit_history_partial = epro::format(L"{}\n{}\n\n{}",
				gDataManager->GetSysString(1449),
				gDataManager->GetSysString(1450),
				BufferIO::DecodeUTF8(repo->history.warning));
		} else {
			grepo->commit_history_partial.assign(gDataManager->GetSysString(1446).data(), gDataManager->GetSysString(1446).size());
		}
	}
	grepo->history_button1->setEnabled(true);
	grepo->history_button2->setEnabled(true);
	if(!repo->is_language) {
		script_dirs.insert(script_dirs.begin(), Utils::ToPathString(repo->script_path));
		auto init_script = epro::format(EPRO_TEXT("{}{}"), script_dirs.front(), EPRO_TEXT("init.lua"));
		if(Utils::FileExists(init_script))
			init_scripts.push_back(std::move(init_script));
		auto script_subdirs = Utils::FindSubfolders(Utils::ToPathString(repo->script_path), 2);
		script_dirs.insert(script_dirs.begin(), std::make_move_iterator(script_subdirs.begin()), std::make_move_iterator(script_subdirs.end()));
		pic_dirs.insert(pic_dirs.begin(), Utils::ToPathString(repo->pics_path));
		if(repo->has_core)
			cores_to_load.insert(cores_to_load.begin(), Utils::ToPathString(repo->core_path));
		auto data_path = Utils::ToPathString(repo->data_path);
		auto lflist_path = Utils::ToPathString(repo->lflist_path);
		if(gdeckManager->LoadLFListSingle(data_path + EPRO_TEXT("lflist.conf")) || gdeckManager->LoadLFListFolder(lflist_path)) {
			gdeckManager->RefreshLFList();
			RefreshLFLists();
		}
	}
}
void Game::LoadServers() {
	for(auto& _config : { &gGameConfig->user_configs, &gGameConfig->configs }) {
		auto& config = *_config;
		auto it = config.find("servers");
		if(it != config.end() && it->is_array()) {
			for(auto& obj : *it) {
				try {
					ServerInfo tmp_server{};
					tmp_server.name = BufferIO::DecodeUTF8(obj.at("name").get_ref<std::string&>());
					tmp_server.address = obj.at("address").get<std::string>();
					tmp_server.roomaddress = obj.at("roomaddress").get<std::string>();
					tmp_server.roomlistport = obj.at("roomlistport").get<uint16_t>();
					tmp_server.duelport = obj.at("duelport").get<uint16_t>();
					{
						auto protocolIt = obj.find("roomlistprotocol");
						if(protocolIt != obj.end() && protocolIt->is_string()) {
							tmp_server.protocol = ServerInfo::GetProtocol(protocolIt->get_ref<std::string&>());
						}
					}
					int i = serverChoice->addItem(tmp_server.name.data());
					if(gGameConfig->lastServer == tmp_server.name)
						serverChoice->setSelected(i);
					ServerLobby::serversVector.push_back(std::move(tmp_server));
				}
				catch(const std::exception& e) {
					ErrorLog("Exception occurred while parsing server entry: {}", e.what());
				}
			}
		}
	}
}
void Game::ShowCardInfo(uint32_t code, bool resize, imgType type) {
	static auto prevtype = imgType::ART;
	if(resize) {
		//Update the text fields beforehand when resizing so that their horizontal size
		//is correct when the text is set and is then broken into pieces
		const auto widthRect = irr::core::recti(Scale(15), 0, Scale(287 * window_scale.X), 10);
		stInfo->setRelativePosition(widthRect);
		stDataInfo->setRelativePosition(widthRect);
		stSetName->setRelativePosition(widthRect);
		stPasscodeScope->setRelativePosition(widthRect);
		stText->setRelativePosition(widthRect);
	}
	if(code == 0) {
		ClearCardInfo(0);
		return;
	}
	auto cd = gDataManager->GetCardData(code);
	if(!cd)
		ClearCardInfo(0);
	bool only_texture = !cd;
	if(showingcard == code) {
		if(!resize && !cardimagetextureloading)
			return;
		only_texture = only_texture || !resize;
	}
	int shouldrefresh = -1;
	auto img = imageManager.GetTextureCard(code, resize ? prevtype : type, false, true, &shouldrefresh);
	cardimagetextureloading = false;
	if(shouldrefresh == 2)
		cardimagetextureloading = true;
	imgCard->setImage(img);
	showingcard = code;
	if(only_texture)
		return;
	auto tmp_code = code;
	if(cd->IsInArtworkOffsetRange())
		tmp_code = cd->alias;
	stName->setText(gDataManager->GetName(tmp_code).data());
	stPasscodeScope->setText(epro::format(L"[{:08}] {}", tmp_code, gDataManager->FormatScope(cd->ot)).data());
	stSetName->setText(L"");
	auto setcodes = cd->setcodes;
	if (cd->alias) {
		auto data = gDataManager->GetCardData(cd->alias);
		if(data)
			setcodes = data->setcodes;
	}
	if (setcodes.size()) {
		stSetName->setText(epro::format(L"{}{}", gDataManager->GetSysString(1329), gDataManager->FormatSetName(setcodes)).data());
	}
	if(cd->type & TYPE_MONSTER) {
		stInfo->setText(epro::format(L"[{}] {} {}", gDataManager->FormatType(cd->type), gDataManager->FormatAttribute(cd->attribute), gDataManager->FormatRace(cd->race)).data());
		std::wstring text;
		if(cd->type & TYPE_LINK){
			if(cd->attack < 0)
				text.append(epro::format(L"?/LINK {}	  ", cd->level));
			else
				text.append(epro::format(L"{}/LINK {}   ", cd->attack, cd->level));
			text.append(gDataManager->FormatLinkMarker(cd->link_marker));
		} else {
			text.append(epro::format(L"[{}{}] ", (cd->type & TYPE_XYZ) ? L"\u2606" : L"\u2605", cd->level));
			if (cd->attack < 0 && cd->defense < 0)
				text.append(L"?/?");
			else if (cd->attack < 0)
				text.append(epro::format(L"?/{}", cd->defense));
			else if (cd->defense < 0)
				text.append(epro::format(L"{}/?", cd->attack));
			else
				text.append(epro::format(L"{}/{}", cd->attack, cd->defense));
		}
		if(cd->type & TYPE_PENDULUM) {
			text.append(epro::format(L"   {}/{}", cd->lscale, cd->rscale));
		}
		stDataInfo->setText(text.data());
	} else {
		if(cd->type & TYPE_SKILL) { // TYPE_SKILL created by hints
			// Hack: Race encodes the character for now
			stInfo->setText(epro::format(L"[{}|{}]", gDataManager->FormatRace(cd->race, true), gDataManager->FormatType(cd->type)).data());
		} else {
			stInfo->setText(epro::format(L"[{}]", gDataManager->FormatType(cd->type)).data());
		}
		if(cd->type & TYPE_LINK) {
			stDataInfo->setText(epro::format(L"LINK {}   {}", cd->level, gDataManager->FormatLinkMarker(cd->link_marker)).data());
		} else
			stDataInfo->setText(L"");
	}
	RefreshCardInfoTextPositions();
	std::wstring englishDesc(gDataManager->GetText(code));
	std::wstring spanishDesc = GetSpanishCardText(code);
	if(!spanishDesc.empty()) {
		stText->setText(spanishDesc.data());
	} else {
		stText->setText(englishDesc.data());
	}
}
void Game::RefreshCardInfoTextPositions() {
	const int xLeft = Scale(15);
	const int xRight = Scale(287 * window_scale.X);
	int offset = Scale(37);
	auto offsetIfVisibleWithContent = [&](irr::gui::IGUIStaticText* st) {
		if (st->isVisible() && wcscmp(st->getText(), L"")) {
			st->setRelativePosition(irr::core::recti(xLeft, offset, xRight, offset + st->getTextHeight()));
			offset += st->getTextHeight();
		}
	};
	offsetIfVisibleWithContent(stInfo);
	offsetIfVisibleWithContent(stDataInfo);
	offsetIfVisibleWithContent(stSetName);
	offsetIfVisibleWithContent(stPasscodeScope);
	stText->setRelativePosition(irr::core::recti(xLeft, offset, xRight, stText->getParent()->getAbsolutePosition().getHeight() - Scale(1)));
}
void Game::ClearCardInfo(int player) {
	imgCard->setImage(imageManager.tCover[player]);
	stName->setText(L"");
	stInfo->setText(L"");
	stDataInfo->setText(L"");
	stSetName->setText(L"");
	stPasscodeScope->setText(L"");
	stText->setText(L"");
	cardimagetextureloading = false;
	showingcard = 0;
}
void Game::AddChatMsg(epro::wstringview msg, int player, int type) {
	for(int i = 7; i > 0; --i) {
		chatMsg[i].swap(chatMsg[i - 1]);
		chatTiming[i] = chatTiming[i - 1];
		chatType[i] = chatType[i - 1];
	}
	chatTiming[0] = 1200.0f;
	chatType[0] = player;
	epro::wstringview sender = L"";
	if(type == 0) {
		gSoundManager->PlaySoundEffect(SoundManager::SFX::CHAT);
		sender = dInfo.selfnames[player];
	} else if(type == 1) {
		gSoundManager->PlaySoundEffect(SoundManager::SFX::CHAT);
		sender = dInfo.opponames[player];
	} else if(type == 2) {
		switch(player) {
		case 7: //local name
			sender = ebNickName->getText();
			break;
		case 8: //system custom message, no prefix.
			gSoundManager->PlaySoundEffect(SoundManager::SFX::CHAT);
			sender = gDataManager->GetSysString(1439);
			break;
		case 9: //error message
			sender = gDataManager->GetSysString(1440);
			break;
		default: //from watcher or unknown
			if(player < 11 || player > 19)
				sender = gDataManager->GetSysString(1441);
		}
	}
	chatMsg[0] = epro::format(L"{}: {}", sender, msg);
	lstChat->addItem(chatMsg[0].data());
}
void Game::AddChatMsg(epro::wstringview name, epro::wstringview msg, int type) {
	for(int i = 7; i > 0; --i) {
		chatMsg[i].swap(chatMsg[i - 1]);
		chatTiming[i] = chatTiming[i - 1];
		chatType[i] = chatType[i - 1];
	}
	chatTiming[0] = 1200.0f;
	switch(type) {
		case STOC_Chat2::PTYPE_DUELIST:
			chatType[0] = 0;
			break;
		case STOC_Chat2::PTYPE_SYSTEM:
			chatType[0] = 12;
			break;
		case STOC_Chat2::PTYPE_SYSTEM_SHOUT:
			chatType[0] = 16;
			break;
		case STOC_Chat2::PTYPE_OBS:
		case STOC_Chat2::PTYPE_SYSTEM_ERROR:
		default:
			chatType[0] = 11;
	}
	if(type == STOC_Chat2::PTYPE_DUELIST || type == STOC_Chat2::PTYPE_OBS)
		chatMsg[0] = epro::format(L"{}: {}", name, msg);
	else
		chatMsg[0] = epro::format(L"System: {}", msg);
	lstChat->addItem(chatMsg[0].data());
	gSoundManager->PlaySoundEffect(SoundManager::SFX::CHAT);
}
void Game::AddLog(epro::wstringview msg, int param) {
	logParam.push_back(param);
	lstLog->addItem(msg.data());
	if(!env->hasFocus(lstLog)) {
		lstLog->setSelected(-1);
	}
	try {
		std::ofstream logFile("duel.log", std::ios::app);
		if(logFile.is_open()) {
			logFile << Utils::ToUTF8IfNeeded(msg) << "\n";
			logFile.flush();
		}
	} catch(...) {}
}
void Game::ClearChatMsg() {
	for(int i = 7; i >= 0; --i) {
		chatTiming[i] = 0;
	}
}
void Game::AddDebugMsg(epro::stringview msg) {
	if (gGameConfig->coreLogOutput & CORE_LOG_TO_CHAT)
		AddChatMsg(BufferIO::DecodeUTF8(msg), 9, 2);
	if (gGameConfig->coreLogOutput & CORE_LOG_TO_FILE)
		ErrorLog("{}: {}", BufferIO::EncodeUTF8(gDataManager->GetSysString(1440)), msg);
}
void Game::ClearTextures() {
	matManager.mCard.setTexture(0, 0);
	imgCard->setImage(imageManager.tCover[0]);
	btnPSAU->setImage();
	btnPSDU->setImage();
	for(int i=0; i<=4; ++i) {
		btnCardSelect[i]->setImage();
		btnCardDisplay[i]->setImage();
	}
	imageManager.ClearTexture();
}
void Game::CloseDuelWindow() {
	for(auto wit = fadingList.begin(); wit != fadingList.end(); ++wit) {
		if(wit->isFadein)
			wit->autoFadeoutFrame = 1;
	}
	mTopMenu->setVisible(false);
	wACMessage->setVisible(false);
	wANAttribute->setVisible(false);
	wANCard->setVisible(false);
	wANNumber->setVisible(false);
	wANRace->setVisible(false);
	wCardImg->setVisible(false);
	wCardSelect->setVisible(false);
	wCardDisplay->setVisible(false);
	wCmdMenu->setVisible(false);
	wFTSelect->setVisible(false);
	wHand->setVisible(false);
	wInfos->setVisible(false);
	wMessage->setVisible(false);
	wOptions->setVisible(false);
	wPhase->setVisible(false);
	wPosSelect->setVisible(false);
	wQuery->setVisible(false);
	wReplayControl->setVisible(false);
	wFileSave->setVisible(false);
	stHintMsg->setVisible(false);
	btnSideOK->setVisible(false);
	btnSideShuffle->setVisible(false);
	btnSideSort->setVisible(false);
	btnSideReload->setVisible(false);
	btnLeaveGame->setVisible(false);
	btnRestartSingle->setVisible(false);
	btnSpectatorSwap->setVisible(false);
	btnChainIgnore->setVisible(false);
	btnChainAlways->setVisible(false);
	btnChainWhenAvail->setVisible(false);
	btnCancelOrFinish->setVisible(false);
	btnShuffle->setVisible(false);
	wChat->setVisible(false);
	lstLog->clear();
	logParam.clear();
	lstHostList->clear();
	DuelClient::hosts.clear();
	ClearTextures();
	stName->setText(L"");
	stInfo->setText(L"");
	stDataInfo->setText(L"");
	stSetName->setText(L"");
	stPasscodeScope->setText(L"");
	stText->setText(L"");
	stTip->setText(L"");
	cardimagetextureloading = false;
	showingcard = 0;
	closeDuelWindow = false;
	closeDoneSignal.Set();
}
void Game::PopupMessage(epro::wstringview text, epro::wstringview caption) {
	std::lock_guard<epro::mutex> lock(popupCheck);
	queued_msg = text.data();
	queued_caption = caption.data();
}
void Game::PopupSaveWindow(epro::wstringview caption, epro::wstringview text, epro::wstringview hint) {
	wFileSave->setText(caption.data());
	ebFileSaveName->setText(text.data());
	stFileSaveHint->setText(hint.data());
	PopupElement(wFileSave);
}
uint8_t Game::LocalPlayer(uint8_t player) {
	return dInfo.isFirst ? player : 1 - player;
}
void Game::UpdateDuelParam() {
	ReloadCBDuelRule();
	for(irr::u32 i = 0; i < cbDuelRule->getItemCount(); ++i) {
		std::wstring nm(cbDuelRule->getItem(i));
		if(nm.find(L"2020") != std::wstring::npos) { cbDuelRule->setSelected((irr::s32)i); break; }
	}
	cbDuelRule->setEnabled(false);
	uint64_t flag = 0;
	for(auto i = 0u; i < sizeofarr(chkCustomRules); ++i) {
		if(chkCustomRules[i]->isChecked()) {
			if(i == 19)
				flag |= DUEL_USE_TRAPS_IN_NEW_CHAIN;
			else if(i == 20)
				flag |= DUEL_6_STEP_BATLLE_STEP;
			else if(i == 21)
				flag |= DUEL_TRIGGER_WHEN_PRIVATE_KNOWLEDGE;
			else if(i > 21)
				flag |= 0x100ULL << (i - 3);
			else
				flag |= 0x100ULL << i;
		}
	}
	constexpr uint32_t limits[] = { TYPE_FUSION, TYPE_SYNCHRO, TYPE_XYZ, TYPE_PENDULUM, TYPE_LINK };
	uint32_t flag2 = 0;
	for (auto i = 0u; i < sizeofarr(chkTypeLimit); ++i) {
		if (chkTypeLimit[i]->isChecked()) {
			flag2 |= limits[i];
		}
	}
	switch (flag) {
	case DUEL_MODE_SPEED: {
		cbDuelRule->setSelected(5);
		if(flag2 == DUEL_MODE_MR5_FORB) {
			cbDuelRule->removeItem(8);
			break;
		}
	}
	[[fallthrough]];
	case DUEL_MODE_RUSH: {
		cbDuelRule->setSelected(6);
		if(flag2 == DUEL_MODE_MR5_FORB) {
			cbDuelRule->removeItem(8);
			break;
		}
	}
	[[fallthrough]];
	case DUEL_MODE_GOAT: {
		cbDuelRule->setSelected(7);
		if(flag2 == DUEL_MODE_MR1_FORB) {
			cbDuelRule->removeItem(8);
			break;
		}
	}
	[[fallthrough]];
	default:
		switch(flag & ~DUEL_TCG_SEGOC_NONPUBLIC) {
	#define CHECK(MR) \
		case DUEL_MODE_MR##MR:{ \
			cbDuelRule->setSelected(MR - 1); \
			if (flag2 == DUEL_MODE_MR##MR##_FORB) { \
				cbDuelRule->removeItem(8); break; } \
			} \
			[[fallthrough]];
			CHECK(1)
			CHECK(2)
			CHECK(3)
			CHECK(4)
			CHECK(5)
	#undef CHECK
		default: {
			cbDuelRule->addItem(gDataManager->GetSysString(1630).data());
			cbDuelRule->setSelected(8);
			break;
		}
		}
		break;
	}
	duel_param = flag;
	forbiddentypes = flag2;
}
void Game::UpdateExtraRules(bool set) {
	for(auto i = 0u; i < sizeofarr(chkRules); i++)
		chkRules[i]->setEnabled(true);
	if(set) {
		for(auto flag = 1u, i = 0u; i < sizeofarr(chkRules); i++, flag = flag << 1) {
			chkRules[i]->setChecked(extra_rules & flag);
		}
		return;
	}
	if(chkRules[0]->isChecked()) {
		chkRules[1]->setEnabled(false);
		chkRules[4]->setEnabled(false);
	}
	if(chkRules[1]->isChecked()) {
		chkRules[0]->setEnabled(false);
		chkRules[4]->setEnabled(false);
	}
	if(chkRules[4]->isChecked()) {
		chkRules[0]->setEnabled(false);
		chkRules[1]->setEnabled(false);
	}
	if(chkRules[5]->isChecked()) {
		chkRules[6]->setEnabled(false);
		chkRules[7]->setEnabled(false);
	}
	if(chkRules[6]->isChecked()) {
		chkRules[5]->setEnabled(false);
		chkRules[7]->setEnabled(false);
	}
	if(chkRules[7]->isChecked()) {
		chkRules[5]->setEnabled(false);
		chkRules[6]->setEnabled(false);
	}
	extra_rules = 0;
	for(auto flag = 1u, i = 0u; i < sizeofarr(chkRules); i++, flag <<= 1) {
		if(chkRules[i]->isChecked())
			extra_rules |= flag;
	}
}
int Game::GetMasterRule(uint64_t param, uint32_t forbidden, int* truerule) {
	if(truerule)
		*truerule = 0;
#define CHECK(MR) case DUEL_MODE_MR##MR:{ if (truerule && forbidden == DUEL_MODE_MR##MR##_FORB) *truerule = MR; break; }
	switch(param) {
		CHECK(1)
		CHECK(2)
		CHECK(3)
		CHECK(4)
		CHECK(5)
	}
#undef CHECK
	if (truerule && !*truerule)
		*truerule = 6;
	if ((param & DUEL_PZONE) && (param & DUEL_SEPARATE_PZONE) && (param & DUEL_EMZONE))
		return 5;
	else if(param & DUEL_EMZONE)
		return 4;
	else if ((param & DUEL_PZONE) && (param & DUEL_SEPARATE_PZONE))
		return 3;
	else
		return 2;
}
void Game::ResizePhaseButtons() {
	if(gGameConfig->alternative_phase_layout) {
		wPhase->setRelativePosition(Resize(940, 80, 990, 340));
		return;
	} else if(!gGameConfig->keep_aspect_ratio) {
		if(dInfo.HasFieldFlag(DUEL_3_COLUMNS_FIELD | DUEL_EMZONE))
			wPhase->setRelativePosition(Resize(480, 290, 855, 350));
		else
			wPhase->setRelativePosition(Resize(480, 310, 855, 330));
		return;
	}

	// do some random magic computation to get the buttons to align properly
	constexpr irr::s32 DEFAULT_X1 = 480;
	constexpr irr::s32 DEFAULT_X2 = 855;
	constexpr irr::s32 DEFAULT_WIDTH = DEFAULT_X2 - DEFAULT_X1;

	const auto ratio = (window_size.Height * 1.6f) / static_cast<float>(window_size.Width);
	const auto total = DEFAULT_WIDTH * (ratio - 1.f) * window_scale.X;
	const auto offx1 = (1.f / 1.85f) * total;
	const auto offx2 = total - offx1;

	irr::s32 x1 = static_cast<irr::s32>(std::round(DEFAULT_X1 * window_scale.X - offx1));
	irr::s32 x2 = static_cast<irr::s32>(std::round(DEFAULT_X2 * window_scale.X + offx2));
	irr::s32 y1, y2;
	if(dInfo.HasFieldFlag(DUEL_3_COLUMNS_FIELD | DUEL_EMZONE)) {
		y1 = static_cast<irr::s32>(std::round(290 * window_scale.Y));
		y2 = static_cast<irr::s32>(std::round(350 * window_scale.Y));
	} else {
		y1 = static_cast<irr::s32>(std::round(310 * window_scale.Y));
		y2 = static_cast<irr::s32>(std::round(330 * window_scale.Y));
	}
	wPhase->setRelativePosition(Scale(x1, y1, x2, y2));
}
void Game::SetPhaseButtons(bool visibility) {
	if(visibility) {
		btnDP->setVisible(gGameConfig->alternative_phase_layout || btnDP->isSubElement());
		btnSP->setVisible(gGameConfig->alternative_phase_layout || btnSP->isSubElement());
		btnM1->setVisible(gGameConfig->alternative_phase_layout || btnM1->isSubElement());
		btnM2->setVisible(gGameConfig->alternative_phase_layout || btnM2->isSubElement());
		btnBP->setVisible(gGameConfig->alternative_phase_layout || btnBP->isSubElement());
		btnEP->setVisible(gGameConfig->alternative_phase_layout || btnEP->isSubElement());
	}

	// set the phase window to the "default" size so that it's easier to
	// work with the relative button positions by using non scaled values
	if(gGameConfig->alternative_phase_layout)
		wPhase->setRelativePosition({ 940, 80, 990, 340 });
	else if(dInfo.HasFieldFlag(DUEL_3_COLUMNS_FIELD | DUEL_EMZONE))
		wPhase->setRelativePosition({ 480, 290, 855, 350 });
	else
		wPhase->setRelativePosition({ 480, 310, 855, 330 });

	auto UpdatePhaseButtons = [&] {
		if(gGameConfig->alternative_phase_layout) {
			btnDP->setRelativePosition({ 0, 0, 50, 20 });
			btnSP->setRelativePosition({ 0, 40, 50, 60 });
			btnM1->setRelativePosition({ 0, 80, 50, 100 });
			btnBP->setRelativePosition({ 0, 120, 50, 140 });
			btnM2->setRelativePosition({ 0, 160, 50, 180 });
			btnEP->setRelativePosition({ 0, 200, 50, 220 });
			btnShuffle->setRelativePosition({ 0, 240, 50, 260 });
			return;
		}
		// reset master rule 4 phase button position
		if(dInfo.HasFieldFlag(DUEL_3_COLUMNS_FIELD)) {
			if(dInfo.HasFieldFlag(DUEL_EMZONE)) {
				btnShuffle->setRelativePosition({ 0, 40, 50, 60 });
				btnDP->setRelativePosition({ 0, 40, 50, 60 });
				btnSP->setRelativePosition({ 0, 40, 50, 60 });
				btnM1->setRelativePosition({ 160, 20, 210, 40 });
				btnBP->setRelativePosition({ 160, 20, 210, 40 });
				btnM2->setRelativePosition({ 160, 20, 210, 40 });
				btnEP->setRelativePosition({ 310, 0, 360, 20 });
				return;
			}
			btnShuffle->setRelativePosition({ 65, 0, 115, 20 });
			btnDP->setRelativePosition({ 65, 0, 115, 20 });
			btnSP->setRelativePosition({ 65, 0, 115, 20 });
			btnM1->setRelativePosition({ 130, 0, 180, 20 });
			btnBP->setRelativePosition({ 195, 0, 245, 20 });
			btnM2->setRelativePosition({ 195, 0, 245, 20 });
			btnEP->setRelativePosition({ 260, 0, 310, 20 });
			return;
		}
		btnDP->setRelativePosition({ 0, 0, 50, 20 });
		btnEP->setRelativePosition({ 320, 0, 370, 20 });
		btnShuffle->setRelativePosition({ 0, 0, 50, 20 });
		if(dInfo.HasFieldFlag(DUEL_EMZONE)) {
			btnSP->setRelativePosition({ 0, 0, 50, 20 });
			btnM1->setRelativePosition({ 160, 0, 210, 20 });
			btnBP->setRelativePosition({ 160, 0, 210, 20 });
			btnM2->setRelativePosition({ 160, 0, 210, 20 });
			return;
		}
		btnSP->setRelativePosition({ 65, 0, 115, 20 });
		btnM1->setRelativePosition({ 130, 0, 180, 20 });
		btnBP->setRelativePosition({ 195, 0, 245, 20 });
		btnM2->setRelativePosition({ 260, 0, 310, 20 });
	};
	UpdatePhaseButtons();
	ResizePhaseButtons();
}
void Game::SetMessageWindow() {
	if(is_building || dInfo.isInDuel) {
		wMessage->setRelativePosition(ResizeWin(400, 185, 880, 385));
		wACMessage->setRelativePosition(ResizeWin(490, 240, 840, 300));
	} else {
		SetCentered(wMessage);
		SetCentered(wACMessage);
	}
}
void Game::ResizeCardinfoWindow(bool keep_ratio) {
	const auto rect = keep_ratio ?
		ResizeWithCappedWidth(1, 1, 1 + CARD_IMG_WRAPPER_WIDTH, 1 + CARD_IMG_WRAPPER_HEIGHT, CARD_IMG_WRAPPER_ASPECT_RATIO) :
		Resize(1, 1, 1 + CARD_IMG_WIDTH + 20, 1 + CARD_IMG_HEIGHT + 18);
	wCardImg->setRelativePosition(rect);
}
bool Game::HasFocus(irr::gui::EGUI_ELEMENT_TYPE type) const {
	irr::gui::IGUIElement* focus = env->getFocus();
	return focus && focus->hasType(type);
}
void Game::RefreshUICoreVersion() {
	if (coreloaded) {
		int major, minor;
		OCG_GetVersion(&major, &minor);
		auto label = corename.length()
			? epro::format(gDataManager->GetSysString(2013), major, minor, corename)
			: epro::format(gDataManager->GetSysString(2010), major, minor);
		stCoreVersion->setText(label.data());
	} else {
		stCoreVersion->setText(L"");
	}
	auto w1 = stVersion->getTextWidth();
	auto w2 = stCoreVersion->getTextWidth();
	wVersion->setRelativePosition(irr::core::recti(0, 0, Scale(20) + std::max({ Scale(280), w1, w2 }), Scale(135)));
}
std::wstring Game::GetLocalizedExpectedCore() {
	return epro::format(gDataManager->GetSysString(2011), OCG_VERSION_MAJOR, OCG_VERSION_MINOR);
}
std::wstring Game::GetLocalizedCompatVersion() {
	return epro::format(gDataManager->GetSysString(2012), PRO_VERSION >> 12, (PRO_VERSION >> 4) & 0xff, PRO_VERSION & 0xf);
}
void Game::ReloadCBSortType() {
	cbSortType->clear();
	for (int i = 1370; i <= 1373; i++)
		cbSortType->addItem(gDataManager->GetSysString(i).data());
	cbSortType->addItem(L"M\u00E1s reciente");
}
void Game::ReloadCBCardType() {
	cbCardType->clear();
	cbCardType->addItem(gDataManager->GetSysString(1310).data());
	cbCardType->addItem(gDataManager->GetSysString(1312).data());
	cbCardType->addItem(gDataManager->GetSysString(1313).data());
	cbCardType->addItem(gDataManager->GetSysString(1314).data());
	cbCardType->addItem(gDataManager->GetSysString(1077).data());
}
void Game::ReloadCBCardType2() {
	cbCardType2->clear();
	cbCardType2->setEnabled(true);
	switch (cbCardType->getSelected()) {
	case 0:
	case 4:
		cbCardType2->setEnabled(false);
		cbCardType2->addItem(gDataManager->GetSysString(1310).data(), 0);
		break;
	case 1:
		cbCardType2->addItem(gDataManager->GetSysString(1080).data(), 0);
		cbCardType2->addItem(gDataManager->GetSysString(1054).data(), TYPE_MONSTER + TYPE_NORMAL);
		cbCardType2->addItem(gDataManager->GetSysString(1055).data(), TYPE_MONSTER + TYPE_EFFECT);
		cbCardType2->addItem(gDataManager->GetSysString(1056).data(), TYPE_MONSTER + TYPE_FUSION);
		cbCardType2->addItem(gDataManager->GetSysString(1057).data(), TYPE_MONSTER + TYPE_RITUAL);
		cbCardType2->addItem(gDataManager->GetSysString(1063).data(), TYPE_MONSTER + TYPE_SYNCHRO);
		cbCardType2->addItem(gDataManager->GetSysString(1073).data(), TYPE_MONSTER + TYPE_XYZ);
		cbCardType2->addItem(gDataManager->GetSysString(1074).data(), TYPE_MONSTER + TYPE_PENDULUM);
		cbCardType2->addItem(gDataManager->GetSysString(1076).data(), TYPE_MONSTER + TYPE_LINK);
		cbCardType2->addItem(gDataManager->GetSysString(1075).data(), TYPE_MONSTER + TYPE_SPSUMMON);
		cbCardType2->addItem(epro::format(L"{}|{}", gDataManager->GetSysString(1054), gDataManager->GetSysString(1062)).data(), TYPE_MONSTER + TYPE_NORMAL + TYPE_TUNER);
		cbCardType2->addItem(epro::format(L"{}|{}", gDataManager->GetSysString(1054), gDataManager->GetSysString(1074)).data(), TYPE_MONSTER + TYPE_NORMAL + TYPE_PENDULUM);
		cbCardType2->addItem(epro::format(L"{}|{}", gDataManager->GetSysString(1063), gDataManager->GetSysString(1062)).data(), TYPE_MONSTER + TYPE_SYNCHRO + TYPE_TUNER);
		cbCardType2->addItem(gDataManager->GetSysString(1062).data(), TYPE_MONSTER + TYPE_TUNER);
		cbCardType2->addItem(gDataManager->GetSysString(1061).data(), TYPE_MONSTER + TYPE_GEMINI);
		cbCardType2->addItem(gDataManager->GetSysString(1060).data(), TYPE_MONSTER + TYPE_UNION);
		cbCardType2->addItem(gDataManager->GetSysString(1059).data(), TYPE_MONSTER + TYPE_SPIRIT);
		cbCardType2->addItem(gDataManager->GetSysString(1071).data(), TYPE_MONSTER + TYPE_FLIP);
		cbCardType2->addItem(gDataManager->GetSysString(1072).data(), TYPE_MONSTER + TYPE_TOON);
		cbCardType2->addItem(gDataManager->GetSysString(1065).data(), TYPE_MONSTER + TYPE_MAXIMUM);
		break;
	case 2:
		cbCardType2->addItem(gDataManager->GetSysString(1080).data(), 0);
		cbCardType2->addItem(gDataManager->GetSysString(1054).data(), TYPE_SPELL);
		cbCardType2->addItem(gDataManager->GetSysString(1066).data(), TYPE_SPELL + TYPE_QUICKPLAY);
		cbCardType2->addItem(gDataManager->GetSysString(1067).data(), TYPE_SPELL + TYPE_CONTINUOUS);
		cbCardType2->addItem(gDataManager->GetSysString(1057).data(), TYPE_SPELL + TYPE_RITUAL);
		cbCardType2->addItem(gDataManager->GetSysString(1068).data(), TYPE_SPELL + TYPE_EQUIP);
		cbCardType2->addItem(gDataManager->GetSysString(1069).data(), TYPE_SPELL + TYPE_FIELD);
		cbCardType2->addItem(gDataManager->GetSysString(1076).data(), TYPE_SPELL + TYPE_LINK);
		break;
	case 3:
		cbCardType2->addItem(gDataManager->GetSysString(1080).data(), 0);
		cbCardType2->addItem(gDataManager->GetSysString(1054).data(), TYPE_TRAP);
		cbCardType2->addItem(gDataManager->GetSysString(1067).data(), TYPE_TRAP + TYPE_CONTINUOUS);
		cbCardType2->addItem(gDataManager->GetSysString(1070).data(), TYPE_TRAP + TYPE_COUNTER);
		break;
	}
}
void Game::ReloadCBLimit() {
	bool white = deckBuilder.filterList && deckBuilder.filterList->whitelist;
	cbLimit->clear();
	cbLimit->addItem(gDataManager->GetSysString(white ? 1269 : 1310).data(), DeckBuilder::LIMITATION_FILTER_NONE);
	cbLimit->addItem(gDataManager->GetSysString(1316).data(), DeckBuilder::LIMITATION_FILTER_BANNED);
	cbLimit->addItem(gDataManager->GetSysString(1317).data(), DeckBuilder::LIMITATION_FILTER_LIMITED);
	cbLimit->addItem(gDataManager->GetSysString(1318).data(), DeckBuilder::LIMITATION_FILTER_SEMI_LIMITED);
	cbLimit->addItem(gDataManager->GetSysString(1320).data(), DeckBuilder::LIMITATION_FILTER_UNLIMITED);
	if(!white) {
		chkAnime->setEnabled(true);
		cbLimit->addItem(gDataManager->GetSysString(1900).data(), DeckBuilder::LIMITATION_FILTER_OCG);
		cbLimit->addItem(gDataManager->GetSysString(1901).data(), DeckBuilder::LIMITATION_FILTER_TCG);
		cbLimit->addItem(gDataManager->GetSysString(1902).data(), DeckBuilder::LIMITATION_FILTER_TCG_OCG);
		cbLimit->addItem(gDataManager->GetSysString(1903).data(), DeckBuilder::LIMITATION_FILTER_PRERELEASE);
		cbLimit->addItem(gDataManager->GetSysString(1910).data(), DeckBuilder::LIMITATION_FILTER_SPEED);
		cbLimit->addItem(gDataManager->GetSysString(1911).data(), DeckBuilder::LIMITATION_FILTER_RUSH);
		cbLimit->addItem(gDataManager->GetSysString(1912).data(), DeckBuilder::LIMITATION_FILTER_LEGEND);
		if(chkAnime->isChecked()) {
			cbLimit->addItem(gDataManager->GetSysString(1265).data(), DeckBuilder::LIMITATION_FILTER_ANIME);
			cbLimit->addItem(gDataManager->GetSysString(1266).data(), DeckBuilder::LIMITATION_FILTER_ILLEGAL);
			cbLimit->addItem(gDataManager->GetSysString(1267).data(), DeckBuilder::LIMITATION_FILTER_VIDEOGAME);
			cbLimit->addItem(gDataManager->GetSysString(1268).data(), DeckBuilder::LIMITATION_FILTER_CUSTOM);
		}
	} else {
		chkAnime->setEnabled(false);
		cbLimit->addItem(gDataManager->GetSysString(1912).data(), DeckBuilder::LIMITATION_FILTER_LEGEND);
		cbLimit->addItem(gDataManager->GetSysString(1266).data(), DeckBuilder::LIMITATION_FILTER_ILLEGAL);
		cbLimit->addItem(gDataManager->GetSysString(1903).data(), DeckBuilder::LIMITATION_FILTER_PRERELEASE);
		cbLimit->addItem(gDataManager->GetSysString(1310).data(), DeckBuilder::LIMITATION_FILTER_ALL);
	}
}
void Game::ReloadCBAttribute() {
	cbAttribute->clear();
	cbAttribute->addItem(gDataManager->GetSysString(1310).data(), 0);
	for (uint32_t filter = 0x1, i = 1010; filter <= ATTRIBUTE_DIVINE; filter <<= 1, i++)
		cbAttribute->addItem(gDataManager->GetSysString(i).data(), filter);
}
void Game::ReloadCBRace() {
	cbRace->clear();
	cbRace->addItem(gDataManager->GetSysString(1310).data(), 0);
	//currently corresponding to RACE_GALAXY
	static constexpr auto CURRENTLY_KNOWN_RACES = 32;
	uint32_t i = 0;
	for(; i < CURRENTLY_KNOWN_RACES; ++i)
		cbRace->addItem(gDataManager->GetSysString(gDataManager->GetRaceStringIndex(i)).data(), i + 1);
	for(; i < 64; ++i) {
		auto idx = gDataManager->GetRaceStringIndex(i);
		if(gDataManager->HasSysString(idx))
			cbRace->addItem(gDataManager->GetSysString(idx).data(), i + 1);
	}
}
void Game::ReloadCBFilterRule() {
	cbFilterRule->clear();
	cbFilterRule->addItem(epro::format(L"[{}]", gDataManager->GetSysString(1225)).data());
	for (auto i = 1900; i <= 1904; ++i)
		cbFilterRule->addItem(gDataManager->GetSysString(i).data());
}
void Game::ReloadCBDuelRule(irr::gui::IGUIComboBox* cb) {
	if (!cb) cb = cbDuelRule;
	cb->clear();
	cb->addItem(gDataManager->GetSysString(1260).data());
	cb->addItem(gDataManager->GetSysString(1261).data());
	cb->addItem(gDataManager->GetSysString(1262).data());
	cb->addItem(gDataManager->GetSysString(1263).data());
	cb->addItem(gDataManager->GetSysString(1264).data());
	cb->addItem(gDataManager->GetSysString(1258).data());
	cb->addItem(gDataManager->GetSysString(1259).data());
	cb->addItem(gDataManager->GetSysString(1248).data());
}
void Game::ReloadCBRule() {
	cbRule->clear();
	for (auto i = 1900; i <= 1904; ++i)
		cbRule->addItem(gDataManager->GetSysString(i).data());
}
void Game::ReloadCBCurrentSkin() {
	gSettings.cbCurrentSkin->clear();
	int selectedSkin = gSettings.cbCurrentSkin->addItem(gDataManager->GetSysString(2065).data());
	for(const auto& skin : skinSystem->listSkins()) {
		auto itemIndex = gSettings.cbCurrentSkin->addItem(Utils::ToUnicodeIfNeeded(skin).data());
		if (gGameConfig->skin == skin)
			selectedSkin = itemIndex;
	}
	gSettings.cbCurrentSkin->setSelected(selectedSkin);
}
void Game::ReloadCBCoreLogOutput() {
	gSettings.cbCoreLogOutput->clear();
	for (uint32_t i = CORE_LOG_NONE; i <= 3; i++) {
		auto itemIndex = gSettings.cbCoreLogOutput->addItem(gDataManager->GetSysString(2000 + i).data(), i);
		if (gGameConfig->coreLogOutput == i) {
			gSettings.cbCoreLogOutput->setSelected(itemIndex);
		}
	}
}
void Game::ReloadCBVsync() {
	gSettings.cbVSync->clear();
	auto max = 12118;
#if (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9) && EDOPRO_WINDOWS
	const auto type = driver->getDriverType();
	if(type == irr::video::EDT_DIRECT3D9 || type == irr::video::EDT_DIRECT3D9_ON_12)
#endif
		max = 12115;
	for(int i = 12114; i <= max; ++i)
		gSettings.cbVSync->addItem(gDataManager->GetSysString(i).data());
}
void Game::ReloadElementsStrings() {
	ShowCardInfo(showingcard, true);

	for(auto& elem : defaultStrings) {
		elem.first->setText(gDataManager->GetSysString(elem.second).data());
	}

	size_t nullLFlist = gdeckManager->_lfList.size() - 1;
	gdeckManager->_lfList[nullLFlist].listName = gDataManager->GetSysString(1442).data();
	auto prev = cbDBLFList->getSelected();
	cbDBLFList->removeItem(static_cast<irr::u32>(nullLFlist));
	cbDBLFList->addItem(gdeckManager->_lfList[nullLFlist].listName.data(), gdeckManager->_lfList[nullLFlist].hash);
	cbDBLFList->setSelected(prev);
	prev = cbHostLFList->getSelected();
	cbHostLFList->removeItem(static_cast<irr::u32>(nullLFlist));
	cbHostLFList->addItem(gdeckManager->_lfList[nullLFlist].listName.data(), gdeckManager->_lfList[nullLFlist].hash);
	cbHostLFList->setSelected(prev);

	prev = cbSortType->getSelected();
	ReloadCBSortType();
	cbSortType->setSelected(prev);

	prev = cbCardType->getSelected();
	ReloadCBCardType();
	cbCardType->setSelected(prev);

	prev = cbCardType2->getSelected();
	ReloadCBCardType2();
	cbCardType2->setSelected(prev);

	prev = cbLimit->getSelected();
	ReloadCBLimit();
	cbLimit->setSelected(prev);

	prev = cbAttribute->getSelected();
	ReloadCBAttribute();
	cbAttribute->setSelected(prev);

	prev = cbRace->getSelected();
	ReloadCBRace();
	cbRace->setSelected(prev);

	if(is_building) {
		btnLeaveGame->setText(gDataManager->GetSysString(1306).data());
	} else if(!dInfo.isReplay && !dInfo.isSingleMode && dInfo.player_type < (dInfo.team1 + dInfo.team2)) {
		btnLeaveGame->setText(gDataManager->GetSysString(1351).data());
	} else if(dInfo.player_type == 7) {
		btnLeaveGame->setText(gDataManager->GetSysString(1350).data());
	} else if(dInfo.isSingleMode) {
		btnLeaveGame->setText(gDataManager->GetSysString(1210).data());
	}

	prev = cbFilterRule->getSelected();
	ReloadCBFilterRule();
	cbFilterRule->setSelected(prev);

	prev = cbDuelRule->getSelected();
	if (prev >= 7) {
		UpdateDuelParam();
	} else {
		ReloadCBDuelRule();
	for(irr::u32 i = 0; i < cbDuelRule->getItemCount(); ++i) {
		std::wstring nm(cbDuelRule->getItem(i));
		if(nm.find(L"2020") != std::wstring::npos) { cbDuelRule->setSelected((irr::s32)i); break; }
	}
	cbDuelRule->setEnabled(false);
		cbDuelRule->setSelected(prev);
	}

	prev = cbHandTestDuelRule->getSelected();
	ReloadCBDuelRule(cbHandTestDuelRule);
	cbHandTestDuelRule->setSelected(prev);

	prev = cbRule->getSelected();
	ReloadCBRule();
	cbRule->setSelected(prev);

	prev = gSettings.cbCoreLogOutput->getSelected();
	ReloadCBCoreLogOutput();
	gSettings.cbCoreLogOutput->setSelected(prev);

	prev = gSettings.cbVSync->getSelected();
	ReloadCBVsync();
	gSettings.cbVSync->setSelected(prev);

	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(1, gDataManager->GetSysString(1225).data());
	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(2, gDataManager->GetSysString(1227).data());
	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(3, gDataManager->GetSysString(1236).data());
	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(4, gDataManager->GetSysString(1226).data());
	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(5, gDataManager->GetSysString(2030).data());
	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(6, gDataManager->GetSysString(2024).data());
	((irr::gui::CGUICustomTable*)roomListTable)->setColumnText(7, gDataManager->GetSysString(1988).data());
	roomListTable->setColumnWidth(0, roomListTable->getColumnWidth(0));

	mTopMenu->setItemText(0, gDataManager->GetSysString(2045).data()); //mRepositoriesInfo
	mTopMenu->setItemText(1, gDataManager->GetSysString(1970).data()); //mAbout
	mTopMenu->setItemText(2, gDataManager->GetSysString(2040).data()); //mVersion
	RefreshUICoreVersion();
	stExpectedCoreVersion->setText(GetLocalizedExpectedCore().data());
	stCompatVersion->setText(GetLocalizedCompatVersion().data());

#define TYPECHK(id,stringid) chkTypeLimit[id]->setText(epro::sprintf(gDataManager->GetSysString(1627), gDataManager->GetSysString(stringid)).data());
	TYPECHK(0, 1056);
	TYPECHK(1, 1063);
	TYPECHK(2, 1073);
	TYPECHK(3, 1074);
	TYPECHK(4, 1076);
#undef TYPECHK

	ReloadCBCurrentSkin();
}
void Game::ResizeRoomListScreen() {
	if(!wRoomListPlaceholder)
		return;
	const int W = window_size.Width;
	const int H = window_size.Height;
	wRoomListPlaceholder->setRelativePosition(irr::core::recti(0, 0, W, H));

	const int navH = (wTopNavBar && wTopNavBar->isVisible()) ? Scale(48) : 0;
	const int padX = std::max(12, (int)(W * 0.015f));
	const int padY = std::max(8, (int)(H * 0.012f));
	const int gap = std::max(8, (int)(W * 0.008f));
	const int innerPad = Scale(10);

	// Titulo superior y subtitulo alineados a la izquierda (estilo ecosistema Ani Dimension)
	const int topY = navH + padY;
	if(stRoomListTitle) {
		stRoomListTitle->setTextAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_CENTER);
		stRoomListTitle->setOverrideColor(irr::video::SColor(255, 248, 250, 252));
		if(loginTitleFont) stRoomListTitle->setOverrideFont(loginTitleFont);
		stRoomListTitle->setRelativePosition(irr::core::recti(padX, topY + Scale(2), padX + Scale(370), topY + Scale(36)));
	}
	if(stRoomListDesc) stRoomListDesc->setVisible(false);
	if(btnRoomListHelp) {
		btnRoomListHelp->setRelativePosition(irr::core::recti(padX + Scale(376), topY + Scale(2), padX + Scale(410), topY + Scale(36)));
		if(tFlatBtnDark) { btnRoomListHelp->setImage(tFlatBtnDark); btnRoomListHelp->setPressedImage(tFlatBtnDark); btnRoomListHelp->setScaleImage(true); btnRoomListHelp->setUseAlphaChannel(true); }
		btnRoomListHelp->setDrawBorder(false);
	}
	if(pnlRoomListTitle) {
		pnlRoomListTitle->setVisible(false);
	}

	const int panelsY = topY + Scale(52);
	const int rowH = Scale(24);
	const int rowGap = Scale(6);
	const int topH = innerPad + 3 * rowH + 2 * rowGap + innerPad;

	// Bloque 1 (Izquierda: Servidor + Usuario) y Bloque 2 (Filtros, Reglas y Opciones)
	const int totalAvailW = W - 2 * padX - gap;
	const int b1W = std::min(Scale(300), std::max(Scale(230), (int)(totalAvailW * 0.30f)));
	const int b1X = padX;
	const int b2X = b1X + b1W + gap;
	const int b2W = (W - padX) - b2X;

	// Bloque 1 (Izquierda): Servidor + Usuario
	if(pnlRoomBlock1)
		pnlRoomBlock1->setRelativePosition(irr::core::recti(b1X, panelsY, b1X + b1W, panelsY + topH));
	const int b1InnerX = b1X + innerPad;
	const int b1LblW = Scale(66);
	const int b1InputX = b1InnerX + b1LblW + Scale(6);
	const int b1InputEnd = b1X + b1W - innerPad;
	const int b1Row1Y = panelsY + innerPad + Scale(6);
	const int b1Row2Y = b1Row1Y + Scale(34);
	if(stRoomServerLbl)
		stRoomServerLbl->setRelativePosition(irr::core::recti(b1InnerX, b1Row1Y + Scale(3), b1InnerX + b1LblW, b1Row1Y + Scale(25)));
	if(serverChoice)
		serverChoice->setRelativePosition(irr::core::recti(b1InputX, b1Row1Y, b1InputEnd, b1Row1Y + Scale(26)));
	if(stRoomUserLbl)
		stRoomUserLbl->setRelativePosition(irr::core::recti(b1InnerX, b1Row2Y + Scale(3), b1InnerX + b1LblW, b1Row2Y + Scale(25)));
	if(ebNickNameOnline)
		ebNickNameOnline->setRelativePosition(irr::core::recti(b1InputX, b1Row2Y, b1InputEnd, b1Row2Y + Scale(26)));

	// Bloque 2 (Centro-Derecha): Selects más cortos + Equipos + Filtro + Checkboxes
	if(pnlRoomBlock2)
		pnlRoomBlock2->setRelativePosition(irr::core::recti(b2X, panelsY, b2X + b2W, panelsY + topH));
	const int bx = b2X + innerPad;
	const int bw = b2W - 2 * innerPad;
	const int by = panelsY + innerPad;
	const int yRow1 = by;
	const int yRow2 = by + rowH + rowGap;
	const int yRow3 = by + 2 * (rowH + rowGap);

	// Selects más cortos (40% del ancho del bloque en vez de 52%)
	const int left2W = std::max(Scale(210), (int)(bw * 0.40f));
	if(cbFilterRule)
		cbFilterRule->setRelativePosition(irr::core::recti(bx, yRow1, bx + left2W, yRow1 + rowH));
	if(cbFilterBanlist)
		cbFilterBanlist->setRelativePosition(irr::core::recti(bx, yRow3, bx + left2W, yRow3 + rowH));

	// Fila 2 alineada exactamente al mismo ancho left2W: [0] vs. [0] Mejor de [0] [Relay]
	const int sp = Scale(4);
	const int numW = Scale(28);
	const int vsW = Scale(24);
	const int bestW = Scale(58);
	int cx = bx;
	if(ebOnlineTeam1)
		ebOnlineTeam1->setRelativePosition(irr::core::recti(cx, yRow2, cx + numW, yRow2 + rowH));
	cx += numW + sp;
	if(stVersus)
		stVersus->setRelativePosition(irr::core::recti(cx, yRow2, cx + vsW, yRow2 + rowH));
	cx += vsW + sp;
	if(ebOnlineTeam2)
		ebOnlineTeam2->setRelativePosition(irr::core::recti(cx, yRow2, cx + numW, yRow2 + rowH));
	cx += numW + sp;
	if(stBestof)
		stBestof->setRelativePosition(irr::core::recti(cx, yRow2, cx + bestW, yRow2 + rowH));
	cx += bestW + sp;
	if(ebOnlineBestOf)
		ebOnlineBestOf->setRelativePosition(irr::core::recti(cx, yRow2, cx + numW, yRow2 + rowH));
	cx += numW + sp;
	if(btnFilterRelayMode)
		btnFilterRelayMode->setRelativePosition(irr::core::recti(cx, yRow2, bx + left2W, yRow2 + rowH));

	// Columna derecha dentro del Bloque 2: Filtro + Checkboxes
	const int right2X = bx + left2W + Scale(16);
	const int right2End = bx + bw;
	const int filterLblW = Scale(48);
	if(ebRoomNameText)
		ebRoomNameText->setRelativePosition(irr::core::recti(right2X, yRow1 + Scale(2), right2X + filterLblW, yRow1 + rowH));
	if(ebRoomName)
		ebRoomName->setRelativePosition(irr::core::recti(right2X + filterLblW + Scale(4), yRow1, right2End, yRow1 + rowH));
	if(chkShowPassword)
		chkShowPassword->setRelativePosition(irr::core::recti(right2X, yRow2, right2End, yRow2 + rowH));
	if(chkShowActiveRooms)
		chkShowActiveRooms->setRelativePosition(irr::core::recti(right2X, yRow3, right2End, yRow3 + rowH));

	// Botones de acción inferiores en orden: Actualizar, Crear Sala, Unirse, Volver al Menú
	const int bottomBtnH = Scale(38);
	const int bottomBtnY = H - padY - bottomBtnH;
	const int btnGap = Scale(12);
	const int totalBtnsW = W - 2 * padX;
	const int btnW = (totalBtnsW - 2 * btnGap) / 3;

	auto setupActionBtn = [&](irr::gui::IGUIButton* b, int idx, const wchar_t* label) {
		if(!b) return;
		int x0 = padX + idx * (btnW + btnGap);
		b->setRelativePosition(irr::core::recti(x0, bottomBtnY, x0 + btnW, bottomBtnY + bottomBtnH));
		b->setAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT);
		if(label) b->setText(label);
		if(tFlatBtnDark) {
			b->setImage(tFlatBtnDark);
			b->setPressedImage(tFlatBtnDark);
			b->setScaleImage(true);
			b->setUseAlphaChannel(true);
		}
		b->setDrawBorder(false);
		if(loginUiFont) b->setOverrideFont(loginUiFont);
	};

	setupActionBtn(btnLanRefresh2, 0, L"Actualizar");
	setupActionBtn(btnCreateHost2, 1, L"Crear Sala");
	setupActionBtn(btnJoinHost2, 2, L"Unirse");
	if(btnJoinCancel2) {
		btnJoinCancel2->setRelativePosition(irr::core::recti(W - padX - Scale(165), topY + Scale(2), W - padX, topY + Scale(36)));
		btnJoinCancel2->setAlignment(irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT, irr::gui::EGUIA_UPPERLEFT);
		btnJoinCancel2->setText(L"Volver a Lobby");
		if(tFlatBtnDark) {
			btnJoinCancel2->setImage(tFlatBtnDark);
			btnJoinCancel2->setPressedImage(tFlatBtnDark);
			btnJoinCancel2->setScaleImage(true);
			btnJoinCancel2->setUseAlphaChannel(true);
		}
		btnJoinCancel2->setDrawBorder(false);
		if(loginCardDescFont) btnJoinCancel2->setOverrideFont(loginCardDescFont);
	}

	// Tabla de salas debajo de los bloques y sobre los botones inferiores
	const int tableTop = panelsY + topH + Scale(8);
	const int tableBottom = bottomBtnY - Scale(8);
	if(roomListTable)
		roomListTable->setRelativePosition(irr::core::recti(padX, tableTop, W - padX, tableBottom));

	ApplyRoomSelectFont(serverChoice);
	ApplyRoomSelectFont(cbFilterRule);
	ApplyRoomSelectFont(cbFilterBanlist);
}
void Game::LayoutHostPrepareChildren() {
	if(!wHostPrepare) return;
	wHostPrepare->setText(L"");
	for(int i = 0; i < 6; ++i) {
		if(imgHostPrepVip[i]) imgHostPrepVip[i]->setVisible(false);
	}
	const auto rect = wHostPrepare->getRelativePosition();
	const int w = rect.getWidth();
	const int h = rect.getHeight();
	if(w <= 0 || h <= 0) return;
	auto sx = [&](int x) -> irr::s32 { return (irr::s32)(x * (w / 928.0f)); };
	auto sy = [&](int y) -> irr::s32 { return (irr::s32)(y * (h / 596.0f)); };
	if(stHostPrepTitle) stHostPrepTitle->setRelativePosition({ sx(15), sy(22), sx(913), sy(46) });
	if(pnlHostPrepRules) pnlHostPrepRules->setRelativePosition({ sx(15), sy(48), sx(913), sy(198) });
	if(stHostPrepRule) stHostPrepRule->setRelativePosition({ sx(24), sy(54), sx(314), sy(194) });
	if(stHostPrepRule2) stHostPrepRule2->setRelativePosition({ sx(322), sy(54), sx(612), sy(194) });
	if(stHostPrepRule3) stHostPrepRule3->setRelativePosition({ sx(620), sy(54), sx(904), sy(194) });
	if(stDeckSelect) stDeckSelect->setRelativePosition({ sx(15), sy(212), sx(130), sy(234) });
	if(cbDeckSelect) cbDeckSelect->setRelativePosition({ sx(135), sy(208), sx(430), sy(236) });
	if(btnHostPrepReady) btnHostPrepReady->setRelativePosition({ sx(445), sy(208), sx(590), sy(236) });
	if(btnHostPrepNotReady) btnHostPrepNotReady->setRelativePosition({ sx(445), sy(208), sx(590), sy(236) });
	if(btnHostPrepStart) btnHostPrepStart->setRelativePosition({ sx(605), sy(208), sx(750), sy(236) });
	if(btnHostPrepCancel) btnHostPrepCancel->setRelativePosition({ sx(765), sy(208), sx(913), sy(236) });
	if(stHostPrepTeamLeft) stHostPrepTeamLeft->setRelativePosition({ sx(15), sy(248), sx(455), sy(270) });
	if(stHostPrepTeamRight) stHostPrepTeamRight->setRelativePosition({ sx(475), sy(248), sx(913), sy(270) });
	if(stHostPrepOB) stHostPrepOB->setRelativePosition({ sx(450), sy(556), sx(560), sy(580) });
	if(btnHostPrepDuelist) btnHostPrepDuelist->setRelativePosition({ sx(568), sy(552), sx(678), sy(582) });
	if(btnHostPrepOB) btnHostPrepOB->setRelativePosition({ sx(686), sy(552), sx(796), sy(582) });
	if(btnHostPrepWindBot) btnHostPrepWindBot->setRelativePosition({ sx(804), sy(552), sx(913), sy(582) });
	for(int i = 0; i < dInfo.team1 && i < 6; ++i) {
		int y = 276 + i * 116;
		if(btnHostPrepKick[i]) btnHostPrepKick[i]->setRelativePosition({ sx(15), sy(y + 40), sx(37), sy(y + 64) });
		if(imgHostPrepAvatar[i]) imgHostPrepAvatar[i]->setRelativePosition({ sx(42), sy(y), sx(150), sy(y + 108) });
		if(stHostPrepDuelist[i]) stHostPrepDuelist[i]->setRelativePosition({ sx(158), sy(y), sx(426), sy(y + 108) });
		if(imgHostPrepFlag[i]) imgHostPrepFlag[i]->setRelativePosition({ sx(164), sy(y + 6), sx(190), sy(y + 24) });
		if(stHostPrepName[i]) stHostPrepName[i]->setRelativePosition({ sx(196), sy(y + 4), sx(338), sy(y + 28) });
		if(imgHostPrepVip[i]) imgHostPrepVip[i]->setRelativePosition({ sx(342), sy(y + 3), sx(422), sy(y + 29) });
		if(chkHostPrepReady[i]) chkHostPrepReady[i]->setRelativePosition({ sx(432), sy(y + 40), sx(456), sy(y + 64) });
	}
	for(int i = dInfo.team1; i < dInfo.team1 + dInfo.team2 && i < 6; ++i) {
		int rIdx = i - dInfo.team1;
		int y = 276 + rIdx * 116;
		if(btnHostPrepKick[i]) btnHostPrepKick[i]->setRelativePosition({ sx(475), sy(y + 40), sx(497), sy(y + 64) });
		if(imgHostPrepAvatar[i]) imgHostPrepAvatar[i]->setRelativePosition({ sx(502), sy(y), sx(610), sy(y + 108) });
		if(stHostPrepDuelist[i]) stHostPrepDuelist[i]->setRelativePosition({ sx(618), sy(y), sx(886), sy(y + 108) });
		if(imgHostPrepFlag[i]) imgHostPrepFlag[i]->setRelativePosition({ sx(624), sy(y + 6), sx(650), sy(y + 24) });
		if(stHostPrepName[i]) stHostPrepName[i]->setRelativePosition({ sx(656), sy(y + 4), sx(798), sy(y + 28) });
		if(imgHostPrepVip[i]) imgHostPrepVip[i]->setRelativePosition({ sx(802), sy(y + 3), sx(882), sy(y + 29) });
		if(chkHostPrepReady[i]) chkHostPrepReady[i]->setRelativePosition({ sx(892), sy(y + 40), sx(916), sy(y + 64) });
	}
}
void Game::OnResize() {
	env->getRootGUIElement()->setRelativePosition(irr::core::recti(0, 0, window_size.Width, window_size.Height));
	{
		const auto waboutcorner = wAbout->getAbsolutePosition().UpperLeftCorner;
		using std::min;
		const auto minwidth = min<uint32_t>(window_size.Width - waboutcorner.X,
											min<uint32_t>(Scale(440), stAbout->getTextWidth() + Scale(10)));
		const auto minheight = min<uint32_t>(window_size.Height - waboutcorner.Y,
											 min<uint32_t>(stAbout->getTextHeight() + Scale(10), Scale(690)));
		stAbout->setRelativePosition(irr::core::recti(10, 10, minwidth, minheight));
	}
	ResizeRoomListScreen();
	if(wAdventureMode)
		ResizeAdventureMode();
	if(wStoreMenu)
		ResizeEconomyScreens();
	ResizeMainMenuScreen();
	ResizeTopNavBar();
	ResizeLoginScreen();
	wBtnSettings->setRelativePosition(ResizeWin(0, 610, 30, 640));
	SetCentered(wCommitsLog);
	SetCentered(updateWindow, false);

	SetCentered(wYdkeManage, false);
	SetCentered(wHandTest, false);

	wCategories->setRelativePosition(ResizeWin(450, 60, 1000, 270));
	wLinkMarks->setRelativePosition(ResizeWin(700, 30, 820, 150));
	stBanlist->setRelativePosition(ResizeWin(10, 9, 100, 29));
	stDeck->setRelativePosition(ResizeWin(10, 39, 100, 59));
	stCategory->setRelativePosition(ResizeWin(10, 5, 70, 25));
	stLimit->setRelativePosition(ResizeWin(205, 5, 280, 25));
	stAttribute->setRelativePosition(ResizeWin(10, 28, 70, 48));
	stRace->setRelativePosition(ResizeWin(10, 51, 70, 71));
	stAttack->setRelativePosition(ResizeWin(205, 28, 280, 48));
	stDefense->setRelativePosition(ResizeWin(205, 51, 280, 71));
	stStar->setRelativePosition(ResizeWin(10, 74, 80, 94));
	stSearch->setRelativePosition(ResizeWin(205, 74, 280, 94));
	stScale->setRelativePosition(ResizeWin(110, 74, 150, 94));

	wLanWindow->setRelativePosition(ResizeWin(220, 100, 800, 520));
	SetCentered(wCreateHost, false);
	wHostPrepare->setRelativePosition(ResizeWin(48, 22, 976, 618));
	LayoutHostPrepareChildren();
	if(wHostPrepareR) wHostPrepareR->setVisible(false);
	if(wHostPrepareL) wHostPrepareL->setVisible(false);
	wRules->setRelativePosition(ResizeWin(630, 100, 1000, 310));
	wSinglePlay->setRelativePosition(ResizeWin(220, 100, 800, 520));
	gBot.window->setRelativePosition(irr::core::vector2di(wHostPrepare->getAbsolutePosition().LowerRightCorner.X, wHostPrepare->getAbsolutePosition().UpperLeftCorner.Y));

	wHand->setRelativePosition(ResizeWin(500, 450, 825, 605));
	wFTSelect->setRelativePosition(ResizeWin(550, 240, 780, 345));
	SetMessageWindow();
	wQuery->setRelativePosition(ResizeWin(490, 200, 840, 340));
	wOptions->setRelativePosition(ResizeWinFromCenter(0, 0, wOptions->getRelativePosition().getWidth(), wOptions->getRelativePosition().getHeight(), 135));
	if(!wPosSelect->isVisible()) wPosSelect->setRelativePosition(ResizeWin(310, 180, 970, 440));
	wCardSelect->setRelativePosition(ResizeWin(300, 65, 1020, 455));
	wCardDisplay->setRelativePosition(ResizeWin(300, 65, 1020, 455));
	wANNumber->setRelativePosition(ResizeWin(550, 200, 780, 295));
	wANCard->setRelativePosition(ResizeWin(430, 170, 840, 370));
	wANAttribute->setRelativePosition(ResizeWin(500, 200, 830, 285));
	wANRace->setRelativePosition(ResizeWin(480, 200, 850, 410));
	wFileSave->setRelativePosition(ResizeWin(510, 200, 820, 320));
	stHintMsg->setRelativePosition(ResizeWin(500, 60, 820, 90));

	ResizeCardinfoWindow(gGameConfig->keep_cardinfo_aspect_ratio);
	for(auto& window : repoInfoGui) {
		window.second.progress2->setRelativePosition(Scale(5, 20 + 15, (300 - 8) * window_scale.X, 20 + 30));
		window.second.history_button2->setRelativePosition(irr::core::recti(ResizeX(200), 5, ResizeX(300 - 5), Scale(20 + 10)));
	}
	stName->setRelativePosition(Scale(10, 10, 287 * window_scale.X, 32));

	auto clearSize = Resize(160, 300 - Scale(7), 260, 325 - Scale(7));
	auto expandSize = Resize(40, 300 - Scale(7), 140, 325 - Scale(7));

	btnClearLog->setRelativePosition(clearSize);
	btnExpandLog->setRelativePosition(expandSize);

	btnClearChat->setRelativePosition(clearSize);
	btnExpandChat->setRelativePosition(expandSize);

	auto lstsSize = Resize(10, 10, infosExpanded ? 1012 : 290, 0);
	lstsSize.LowerRightCorner.Y = expandSize.UpperLeftCorner.Y - Scale(10);

	lstLog->setRelativePosition(lstsSize);
	lstChat->setRelativePosition(lstsSize);

	imageManager.ClearTexture(true);
	btnPSAD->setImage(imageManager.tCover[0]);
	btnPSDD->setImage(imageManager.tCover[0]);

	ShowCardInfo(showingcard, true);

	tabSystem->setRelativePosition({ {}, tabSystem->getParent()->getAbsolutePosition().getSize() });
	auto repos_with_min_x = [x=std::min(tabSystem->getSubpanel()->getRelativePosition().getWidth() - 21, Scale(300))](irr::gui::IGUIElement* elem) {
		auto cur_pos = elem->getRelativePosition();
		cur_pos.LowerRightCorner.X = x;
		elem->setRelativePosition(cur_pos);
	};

	repos_with_min_x(tabSettings.scrSoundVolume);
	repos_with_min_x(tabSettings.scrMusicVolume);
	repos_with_min_x(btnTabShowSettings);

	SetCentered(gSettings.window);

	ResizePhaseButtons();

	auto prev = roomListTable->getSelected();

	roomListTable->setRelativePosition(irr::core::recti(ResizeX(1), chkShowActiveRooms->getRelativePosition().LowerRightCorner.Y + ResizeY(10), ResizeX(1024 - 2), btnLanRefresh2->getRelativePosition().UpperLeftCorner.Y - ResizeY(25)));
	roomListTable->setColumnWidth(0, window_scale.X * Scale(30));  // lock
	roomListTable->setColumnWidth(1, window_scale.X * Scale(110)); // Allowed Cards:
	roomListTable->setColumnWidth(2, window_scale.X * Scale(150)); // Duel Mode:
	roomListTable->setColumnWidth(3, window_scale.X * Scale(50));  // Master Rule
	roomListTable->setColumnWidth(4, window_scale.X * Scale(130)); // Forbidden List:
	roomListTable->setColumnWidth(5, window_scale.X * Scale(115)); // Players:
	roomListTable->setColumnWidth(6, window_scale.X * Scale(355)); // Notes:
	roomListTable->setColumnWidth(7, window_scale.X * Scale(60));  // Status
	roomListTable->addRow(roomListTable->getRowCount());
	roomListTable->removeRow(roomListTable->getRowCount() - 1);
	roomListTable->setSelected(prev);
}
irr::core::recti Game::Resize(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2) const {
	x = x * window_scale.X;
	y = y * window_scale.Y;
	x2 = x2 * window_scale.X;
	y2 = y2 * window_scale.Y;
	return Scale(x, y, x2, y2);
}
irr::core::recti Game::Resize(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2, irr::s32 dx, irr::s32 dy, irr::s32 dx2, irr::s32 dy2) const {
	x = x * window_scale.X + dx;
	y = y * window_scale.Y + dy;
	x2 = x2 * window_scale.X + dx2;
	y2 = y2 * window_scale.Y + dy2;
	return Scale(x, y, x2, y2);
}
irr::core::vector2di Game::Resize(irr::s32 x, irr::s32 y, bool reverse) const {
	if(reverse) {
		x = (x / window_scale.X) / gGameConfig->dpi_scale;
		y = (y / window_scale.Y) / gGameConfig->dpi_scale;
	} else {
		x = x * window_scale.X * gGameConfig->dpi_scale;
		y = y * window_scale.Y * gGameConfig->dpi_scale;
	}
	return { x, y };
}

// Resizes the bounds and caps the width if necessary to maintain the provided targetAspectRatio.
// This prevents the GUI element from appearing too wide if its width is overproportional.
irr::core::recti Game::ResizeWithCappedWidth(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2, float targetAspectRatio, bool scale) const {
	x *= window_scale.X;
	y *= window_scale.Y;
	x2 *= window_scale.X;
	y2 *= window_scale.Y;

	const auto dx = x2 - x;
	const auto dy = y2 - y;
	const auto incx = static_cast<irr::s32>(dy * targetAspectRatio);
	if(dx > incx) {
		x2 = x + incx;
	} /* else {
		y2 = y + dx / targetAspectRatio;
	} */ // This commented out part is left in case it is ever necessary to adjust the height too to maintain the aspect ratio.

	return scale ? Scale(x, y, x2, y2) : irr::core::recti{ x, y, x2, y2 };
}

irr::core::recti Game::ResizeWin(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2, bool chat) const {
	irr::s32 sx = x2 - x;
	irr::s32 sy = y2 - y;
	if(chat) {
		y = window_size.Height - sy;
		x2 = window_size.Width;
		y2 = y + sy;
		return Scale(x, y, x2, y2);
	}
	x = (x + sx / 2) * window_scale.X - sx / 2;
	y = (y + sy / 2) * window_scale.Y - sy / 2;
	x2 = sx + x;
	y2 = sy + y;
	return Scale(x, y, x2, y2);
}
void Game::SetCentered(irr::gui::IGUIElement* elem, bool use_offset) const {
	if(use_offset && (is_building || dInfo.isInDuel))
		elem->setRelativePosition(ResizeWinFromCenter(0, 0, elem->getRelativePosition().getWidth(), elem->getRelativePosition().getHeight(), Scale(155)));
	else
		elem->setRelativePosition(ResizeWinFromCenter(0, 0, elem->getRelativePosition().getWidth(), elem->getRelativePosition().getHeight()));
}
irr::core::recti Game::ResizeElem(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2, bool scale) const {
	irr::s32 sx = x2 - x;
	irr::s32 sy = y2 - y;
	x = (x + sx / 2 - 100) * window_scale.X - sx / 2 + 100;
	y = y * window_scale.Y;
	x2 = sx + x;
	y2 = sy + y;
	return scale ? Scale(x, y, x2, y2) : irr::core::recti{x, y, x2, y2};
}
irr::core::recti Game::ResizePhaseHint(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2, irr::s32 width) const {
	auto res = Resize(x, y, x2, y2);
	res.UpperLeftCorner.X -= width / 2;
	return res;
}
irr::core::recti Game::ResizeWinFromCenter(irr::s32 x, irr::s32 y, irr::s32 x2, irr::s32 y2, irr::s32 xoff, irr::s32 yoff) const {
	auto size = driver->getScreenSize();
	irr::core::recti rect(0, 0, size.Width, size.Height);
	auto center = rect.getCenter();
	irr::core::dimension2du sizes((x + x2) / 2, (y + y2) / 2);
	return irr::core::recti((center.X - sizes.Width) + xoff, center.Y - sizes.Height + yoff, center.X + sizes.Width + xoff, center.Y + sizes.Height + yoff);
}
void Game::ValidateName(irr::gui::IGUIElement* obj) {
	std::wstring text = obj->getText();
	const auto oldsize = text.size();
	static constexpr wchar_t chars[] = LR"(<>:"/\|?*)";
	for(auto& forbid : chars)
		text.erase(std::remove(text.begin(), text.end(), forbid), text.end());
	if(text.size() != oldsize)
		obj->setText(text.data());
}
epro::path_string Game::FindScript(epro::path_stringview name, irr::io::IReadFile** retarchive) {
	for(auto& path : script_dirs) {
		if(path == EPRO_TEXT("archives")) {
			if(auto tmp = Utils::FindFileInArchives(EPRO_TEXT("script/"), name)) {
				if(retarchive)
					*retarchive = tmp;
				else
					tmp->drop();
				return path;
			}
		} else {
			auto tmp = path + name.data();
			if(Utils::FileExists(tmp))
				return tmp;
		}
	}
	if(Utils::FileExists(name))
		return name.data();
	return EPRO_TEXT("");
}
static inline void seek(irr::io::IReadFile& file) { file.seek(0); }
static inline void seek(FileStream& file) { file.seekg(0); }
std::vector<char> Game::FindAndReadScript(epro::stringview name) {
	irr::io::IReadFile* tmp{ nullptr };
	auto path = FindScript(Utils::ToPathString(name), &tmp);
	return ReadScript(path, tmp);
}
std::vector<char> Game::ReadScript(epro::path_stringview path, irr::io::IReadFile* archive) {
	auto SkipBom = [](auto& stream) -> auto& {
		char bom[3]{};
		stream.read(bom, 3);
		if(bom[0] != '\xEF' || bom[1] != '\xBB' || bom[2] != '\xBF')
			seek(stream);
		return stream;
	};
	if(archive) {
		SkipBom(*archive);
		std::vector<char> buffer(archive->getSize() - archive->getPos());
		if(archive->read(buffer.data(), buffer.size()) != buffer.size())
			buffer.clear();
		archive->drop();
		return buffer;
	}
	if(path.empty())
		return {};
	FileStream script{ path.data(), FileStream::in | FileStream::binary };
	if(!script.fail())
		return { std::istreambuf_iterator<char>(SkipBom(script)), std::istreambuf_iterator<char>() };
	return {};
}
bool Game::LoadScript(OCG_Duel pduel, epro::stringview script_name) {
	auto buf = FindAndReadScript(script_name);
	return buf.size() && OCG_LoadScript(pduel, buf.data(), static_cast<uint32_t>(buf.size()), script_name.data());
}
OCG_Duel Game::SetupDuel(OCG_DuelOptions opts) {
	opts.cardReader = DataManager::CardReader;
	opts.payload1 = gDataManager;
	opts.scriptReader = ScriptReader;
	opts.payload2 = this;
	opts.logHandler = MessageHandler;
	opts.payload3 = this;
	opts.enableUnsafeLibraries = 1;
	OCG_Duel pduel = nullptr;
	OCG_CreateDuel(&pduel, &opts);
	LoadScript(pduel, "constant.lua");
	LoadScript(pduel, "utility.lua");
	for(const auto& script : init_scripts) {
		auto buf = ReadScript(script);
		if(buf.size())
			OCG_LoadScript(pduel, buf.data(), static_cast<uint32_t>(buf.size()), Utils::ToUTF8IfNeeded(script).data());
	}
	return pduel;
}
int Game::ScriptReader(void* payload, OCG_Duel duel, const char* name) {
	return static_cast<Game*>(payload)->LoadScript(duel, name);
}
void Game::MessageHandler(void* payload, const char* string, int type) {
	Game* game = static_cast<Game*>(payload);
	std::stringstream ss(string);
	std::string str;
	while(std::getline(ss, str)) {
		auto pos = str.find('\r');
		if(str.size() && pos != std::string::npos)
			str.erase(pos);
		if(!game->dInfo.isReplay)
			game->AddDebugMsg(str);
		if(type > 1)
			epro::print("{}\n", str);
	}
}
void Game::UpdateDownloadBar(int percentage, int cur, int tot, const char* filename, bool is_new, void* payload) {
	Game* game = static_cast<Game*>(payload);
	std::lock_guard<epro::mutex> lk(game->progressStatusLock);
	auto& status = game->progressStatus;
	status.progressBottom = percentage;
	game->updateProgressBottom->setProgress(percentage);
	if((status.newFile |= is_new) == true)
		status.progressText = epro::format(L"{}\n{}",
										  epro::format(gDataManager->GetSysString(1462), BufferIO::DecodeUTF8(filename)),
										  epro::format(gDataManager->GetSysString(1464), cur, tot));
}
void Game::UpdateUnzipBar(unzip_payload* payload) {
	UnzipperPayload* unzipper = static_cast<UnzipperPayload*>(payload->payload);
	Game* game = static_cast<Game*>(unzipper->payload);
	std::lock_guard<epro::mutex> lk(game->progressStatusLock);
	auto& status = game->progressStatus;
	// current archive
	if((status.newFile |= payload->is_new) == true) {
		status.progressText = epro::format(L"{}\n{}",
										  epro::format(gDataManager->GetSysString(1463), Utils::ToUnicodeIfNeeded(unzipper->filename)),
										  epro::format(gDataManager->GetSysString(1464), unzipper->cur, unzipper->tot));
		status.subProgressText = epro::format(gDataManager->GetSysString(1465), Utils::ToUnicodeIfNeeded(payload->filename));
	}
	status.progressTop = static_cast<irr::s32>(((double)payload->cur / (double)payload->tot) * 100);
	// current file in archive
	status.progressBottom = payload->percentage;
}
void Game::PopulateResourcesDirectories() {
	if(Utils::FileExists(EPRO_TEXT("./init.lua")))
		init_scripts.push_back(EPRO_TEXT("./init.lua"));
	script_dirs.push_back(EPRO_TEXT("./expansions/script/"));
	auto expansions_subdirs = Utils::FindSubfolders(EPRO_TEXT("./expansions/script/"));
	script_dirs.insert(script_dirs.end(), std::make_move_iterator(expansions_subdirs.begin()), std::make_move_iterator(expansions_subdirs.end()));
	script_dirs.push_back(EPRO_TEXT("archives"));
	script_dirs.push_back(EPRO_TEXT("./script/"));
	auto script_subdirs = Utils::FindSubfolders(EPRO_TEXT("./script/"));
	script_dirs.insert(script_dirs.end(), std::make_move_iterator(script_subdirs.begin()), std::make_move_iterator(script_subdirs.end()));
	pic_dirs.push_back(EPRO_TEXT("./expansions/pics/"));
	pic_dirs.push_back(EPRO_TEXT("archives"));
	pic_dirs.push_back(EPRO_TEXT("./pics/"));
	cover_dirs.push_back(EPRO_TEXT("./expansions/pics/cover/"));
	cover_dirs.push_back(EPRO_TEXT("archives"));
	cover_dirs.push_back(EPRO_TEXT("./pics/cover/"));
	field_dirs.push_back(EPRO_TEXT("./expansions/pics/field/"));
	field_dirs.push_back(EPRO_TEXT("archives"));
	field_dirs.push_back(EPRO_TEXT("./pics/field/"));
}

void Game::PopulateLocales() {
	locales.clear();
	for(auto& locale : Utils::FindSubfolders(EPRO_TEXT("./config/languages/"), 1, false)) {
		locales.emplace_back(locale, std::vector<epro::path_string>());
	}
}

void Game::ApplyLocale(size_t index, bool forced) {
	static size_t previndex = 0;
	if(index > locales.size())
		return;
	if(previndex == index && !forced)
		return;
	previndex = index;
	gDataManager->ClearLocaleStrings();
	gDataManager->ClearLocaleTexts();
	if(index > 0) {
		try {
			gGameConfig->locale = locales[index - 1].first;
			auto locale = epro::format(EPRO_TEXT("./config/languages/{}"), gGameConfig->locale);
			for(auto& file : Utils::FindFiles(locale, { EPRO_TEXT("cdb") })) {
				gDataManager->LoadLocaleDB(epro::format(EPRO_TEXT("{}/{}"), locale, file));
			}
			gDataManager->LoadLocaleStrings(epro::format(EPRO_TEXT("{}/strings.conf"), locale));
			auto& extra = locales[index - 1].second;
			bool refresh_db = false;
			for(auto& path : extra) {
				for(auto& file : Utils::FindFiles(path, { EPRO_TEXT("cdb") }, 0))
					refresh_db = gDataManager->LoadLocaleDB(path + file) || refresh_db;
				gDataManager->LoadLocaleStrings(path + EPRO_TEXT("strings.conf"));
			}
			if(refresh_db && is_building && deckBuilder.results.size())
				deckBuilder.StartFilter(true);
		}
		catch(...) {
			return;
		}
	} else
		gGameConfig->locale = EPRO_TEXT("en");
	ReloadElementsStrings();
}

static constexpr int kAniTelRingSize = 32;
static char g_aniTelRing[kAniTelRingSize][96] = {};
static std::atomic<uint32_t> g_aniTelIdx{ 0 };
static char g_aniTelLastMsg[64] = "";
static std::atomic<uint32_t> g_aniTelLastCard{ 0 };
static char g_aniTelUser[64] = "";
static char g_aniTelMode[32] = "MENU";
static std::atomic<bool> g_aniDuelLogActive{ false };
static std::atomic<bool> g_aniDuelWorkerStarted{ false };
static std::mutex g_aniDuelLogMutex;
static std::condition_variable g_aniDuelLogCv;
static std::string g_aniDuelId = "";
static std::string g_aniDuelPendingLines = "";
static std::string g_aniDuelPendingEstado = "EN_CURSO";
static bool g_aniDuelForceFlush = false;
static size_t AniTelemetryDiscardCb(void* contents, size_t size, size_t nmemb, void*);

static void AniPostDuelLogSync(const nlohmann::json& payload) {
	try {
		std::string body = payload.dump();
		auto hosts = GetCandidateApiHosts();
		for(const auto& host : hosts) {
			CURL* curl = curl_easy_init();
			if(!curl) break;
			std::string url = host + "/api/client/duel-log";
			struct curl_slist* headers = nullptr;
			headers = curl_slist_append(headers, "Content-Type: application/json");
			curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
			curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
			curl_easy_setopt(curl, CURLOPT_POST, 1L);
			curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
			curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, AniTelemetryDiscardCb);
			curl_easy_setopt(curl, CURLOPT_TIMEOUT, 6L);
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
			curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
			CURLcode res = curl_easy_perform(curl);
			long http_code = 0;
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
			curl_slist_free_all(headers);
			curl_easy_cleanup(curl);
			if(res == CURLE_OK && http_code >= 200 && http_code < 300) {
				OnApiHostSucceeded(host);
				break;
			}
		}
	} catch(...) {}
}

static void AniEnsureDuelLogWorker() {
	if(g_aniDuelWorkerStarted.exchange(true)) return;
	std::thread([]() {
		while(true) {
			std::string duelIdCopy, chunkCopy, estadoCopy, userCopy, modeCopy, lastMsgCopy;
			uint32_t lastCardCopy = 0;
			{
				std::unique_lock<std::mutex> lk(g_aniDuelLogMutex);
				g_aniDuelLogCv.wait_for(lk, std::chrono::milliseconds(300), []() {
					return g_aniDuelForceFlush || g_aniDuelPendingLines.size() >= 256;
				});
				if(g_aniDuelId.empty() || (g_aniDuelPendingLines.empty() && !g_aniDuelForceFlush)) {
					continue;
				}
				duelIdCopy = g_aniDuelId;
				chunkCopy.swap(g_aniDuelPendingLines);
				estadoCopy = g_aniDuelPendingEstado;
				g_aniDuelForceFlush = false;
				userCopy = g_aniTelUser[0] ? std::string(g_aniTelUser) : std::string("Anonimo");
				modeCopy = g_aniTelMode[0] ? std::string(g_aniTelMode) : std::string("DUEL");
				lastMsgCopy = g_aniTelLastMsg;
				lastCardCopy = g_aniTelLastCard.load();
			}
			nlohmann::json payload;
			payload["duelId"] = duelIdCopy;
			payload["usuario"] = userCopy;
			payload["plataforma"] =
#if EDOPRO_ANDROID
				"ANDROID";
#elif EDOPRO_IOS
				"IOS";
#else
				"PC";
#endif
			payload["modo"] = modeCopy;
			payload["estado"] = estadoCopy;
			payload["ultimoMsg"] = lastMsgCopy;
			payload["ultimaCarta"] = lastCardCopy;
			payload["contenido"] = chunkCopy;
			AniPostDuelLogSync(payload);
		}
	}).detach();
}

static void AniWriteCrashFileSync(const char* sigName) {
	FILE* f = std::fopen("last_crash.txt", "wb");
	if(!f) return;
	std::fprintf(f, "TIPO=CRASH\n");
	std::fprintf(f, "SENAL=%s\n", sigName ? sigName : "UNKNOWN");
	std::fprintf(f, "USUARIO=%s\n", g_aniTelUser[0] ? g_aniTelUser : "Anonimo");
	std::fprintf(f, "MODO=%s\n", g_aniTelMode[0] ? g_aniTelMode : "MENU");
	std::fprintf(f, "ULTIMO_MSG=%s\n", g_aniTelLastMsg);
	std::fprintf(f, "ULTIMA_CARTA=%u\n", static_cast<unsigned>(g_aniTelLastCard.load()));
	std::fprintf(f, "BREADCRUMBS=");
	uint32_t total = g_aniTelIdx.load();
	uint32_t count = total < static_cast<uint32_t>(kAniTelRingSize) ? total : static_cast<uint32_t>(kAniTelRingSize);
	uint32_t start = total - count;
	for(uint32_t i = 0; i < count; ++i) {
		const char* item = g_aniTelRing[(start + i) % kAniTelRingSize];
		if(item[0]) {
			if(i > 0) std::fprintf(f, " | ");
			std::fprintf(f, "%s", item);
		}
	}
	std::fprintf(f, "\n");
	std::fflush(f);
	std::fclose(f);
}

static void AniCrashSignalHandler(int sig) {
	const char* name = "SIG_UNKNOWN";
	if(sig == SIGSEGV) name = "SIGSEGV";
	else if(sig == SIGABRT) name = "SIGABRT";
	else if(sig == SIGFPE) name = "SIGFPE";
	else if(sig == SIGILL) name = "SIGILL";
#ifdef SIGBUS
	else if(sig == SIGBUS) name = "SIGBUS";
#endif
	AniWriteCrashFileSync(name);
	std::signal(sig, SIG_DFL);
	std::raise(sig);
}

static size_t AniTelemetryDiscardCb(void* contents, size_t size, size_t nmemb, void*) {
	return size * nmemb;
}

static void AniSendTelemetryAsync(nlohmann::json payload) {
	std::thread([payload = std::move(payload)]() {
		try {
			std::string body = payload.dump();
			auto hosts = GetCandidateApiHosts();
			for(const auto& host : hosts) {
				CURL* curl = curl_easy_init();
				if(!curl) break;
				std::string url = host + "/api/client/telemetry";
				struct curl_slist* headers = nullptr;
				headers = curl_slist_append(headers, "Content-Type: application/json");
				curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
				curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
				curl_easy_setopt(curl, CURLOPT_POST, 1L);
				curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
				curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
				curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, AniTelemetryDiscardCb);
				curl_easy_setopt(curl, CURLOPT_TIMEOUT, 6L);
				curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
				curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
				curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
				CURLcode res = curl_easy_perform(curl);
				long http_code = 0;
				curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
				curl_slist_free_all(headers);
				curl_easy_cleanup(curl);
				if(res == CURLE_OK && http_code >= 200 && http_code < 300) {
					OnApiHostSucceeded(host);
					break;
				}
			}
		} catch(...) {}
	}).detach();
}

void Game::PushDuelBreadcrumb(const char* tag, uint32_t cardCode) {
	if(!tag) return;
	if(!loggedInUser.empty()) {
		size_t pos = 0;
		for(wchar_t c : loggedInUser) {
			if(pos + 1 >= sizeof(g_aniTelUser)) break;
			if(c >= 32 && c < 127) g_aniTelUser[pos++] = static_cast<char>(c);
		}
		g_aniTelUser[pos] = '\0';
	}
	const char* mode = isAdventureMode ? "NPC" : (dInfo.isInDuel ? "PVP" : (dInfo.isInLobby ? "LOBBY" : "MENU"));
	std::snprintf(g_aniTelMode, sizeof(g_aniTelMode), "%s", mode);
	std::snprintf(g_aniTelLastMsg, sizeof(g_aniTelLastMsg), "%s", tag);
	if(cardCode != 0) {
		g_aniTelLastCard.store(cardCode);
	}
	uint32_t idx = g_aniTelIdx.fetch_add(1);
	char* slot = g_aniTelRing[idx % kAniTelRingSize];
	if(cardCode != 0) {
		std::snprintf(slot, 96, "%s(%u)", tag, static_cast<unsigned>(cardCode));
	} else {
		std::snprintf(slot, 96, "%s", tag);
	}
	if(g_aniDuelLogActive.load()) {
		char lineBuf[160];
		if(cardCode != 0)
			std::snprintf(lineBuf, sizeof(lineBuf), "[%u] %s carta=%u\n", static_cast<unsigned>(idx), tag, static_cast<unsigned>(cardCode));
		else
			std::snprintf(lineBuf, sizeof(lineBuf), "[%u] %s\n", static_cast<unsigned>(idx), tag);
		{
			std::lock_guard<std::mutex> lk(g_aniDuelLogMutex);
			g_aniDuelPendingLines.append(lineBuf);
			if(std::strncmp(tag, "CLICK_", 6) == 0 || std::strncmp(tag, "SENT_", 5) == 0 || std::strncmp(tag, "MSG_SET", 7) == 0) {
				g_aniDuelForceFlush = true;
			}
		}
		g_aniDuelLogCv.notify_one();
	}
}

void Game::StartLiveDuelLog(const char* modeTag) {
	if(!loggedInUser.empty()) {
		size_t pos = 0;
		for(wchar_t c : loggedInUser) {
			if(pos + 1 >= sizeof(g_aniTelUser)) break;
			if(c >= 32 && c < 127) g_aniTelUser[pos++] = static_cast<char>(c);
		}
		g_aniTelUser[pos] = '\0';
	}
	const char* m = modeTag ? modeTag : (isAdventureMode ? "NPC" : "PVP");
	std::snprintf(g_aniTelMode, sizeof(g_aniTelMode), "%s", m);
	auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	char idBuf[96];
	const char* plat =
#if EDOPRO_ANDROID
		"ANDROID";
#elif EDOPRO_IOS
		"IOS";
#else
		"PC";
#endif
	std::snprintf(idBuf, sizeof(idBuf), "%s_%s_%s_%lld_%u",
		g_aniTelUser[0] ? g_aniTelUser : "Anonimo", plat, m,
		static_cast<long long>(ms), static_cast<unsigned>(std::rand() % 9000 + 1000));
	{
		std::lock_guard<std::mutex> lk(g_aniDuelLogMutex);
		g_aniDuelId = idBuf;
		g_aniDuelPendingLines = "[0] DUEL_START\n";
		g_aniDuelPendingEstado = "EN_CURSO";
		g_aniDuelForceFlush = true;
	}
	g_aniDuelLogActive.store(true);
	AniEnsureDuelLogWorker();
	g_aniDuelLogCv.notify_one();
}

void Game::FinishAndUploadDuelLog(const char* estado) {
	if(!g_aniDuelLogActive.exchange(false)) return;
	const char* est = estado ? estado : "DUEL_OK";
	{
		std::lock_guard<std::mutex> lk(g_aniDuelLogMutex);
		g_aniDuelPendingLines.append("=== FIN DUELO (");
		g_aniDuelPendingLines.append(est);
		g_aniDuelPendingLines.append(") ===\n");
		g_aniDuelPendingEstado = est;
		g_aniDuelForceFlush = true;
	}
	g_aniDuelLogCv.notify_one();
}

void Game::InstallCrashHandlers() {
	std::signal(SIGSEGV, AniCrashSignalHandler);
	std::signal(SIGABRT, AniCrashSignalHandler);
	std::signal(SIGFPE, AniCrashSignalHandler);
	std::signal(SIGILL, AniCrashSignalHandler);
#ifdef SIGBUS
	std::signal(SIGBUS, AniCrashSignalHandler);
#endif
}

void Game::UploadPendingCrashReport() {
	std::ifstream f("last_crash.txt");
	if(!f.is_open()) return;
	nlohmann::json payload;
	payload["plataforma"] =
#if EDOPRO_ANDROID
		"ANDROID";
#elif EDOPRO_IOS
		"IOS";
#else
		"PC";
#endif
	payload["version"] = "1.0.0";
	payload["tipo"] = "CRASH";
	payload["detalle"] = "Reporte automatico tras cierre inesperado anterior";
	std::string line;
	while(std::getline(f, line)) {
		if(!line.empty() && line.back() == '\r') line.pop_back();
		auto pos = line.find('=');
		if(pos == std::string::npos) continue;
		std::string k = line.substr(0, pos);
		std::string v = line.substr(pos + 1);
		if(k == "TIPO") payload["tipo"] = v;
		else if(k == "SENAL") payload["senal"] = v;
		else if(k == "USUARIO") payload["usuario"] = v;
		else if(k == "MODO") payload["modo"] = v;
		else if(k == "ULTIMO_MSG") payload["ultimoMsg"] = v;
		else if(k == "ULTIMA_CARTA") {
			try { payload["ultimaCarta"] = static_cast<uint32_t>(std::stoul(v)); } catch(...) { payload["ultimaCarta"] = 0; }
		}
		else if(k == "BREADCRUMBS") payload["breadcrumbs"] = v;
	}
	f.close();
	std::remove("last_crash.txt");
	AniSendTelemetryAsync(std::move(payload));
}

void Game::ReportClientTelemetry(const char* tipo, const char* senal, const char* detalle) {
	nlohmann::json payload;
	std::string usr;
	for(wchar_t c : loggedInUser) {
		if(c >= 32 && c < 127) usr.push_back(static_cast<char>(c));
	}
	payload["usuario"] = !usr.empty() ? usr : (g_aniTelUser[0] ? std::string(g_aniTelUser) : std::string("Anonimo"));
	payload["plataforma"] =
#if EDOPRO_ANDROID
		"ANDROID";
#elif EDOPRO_IOS
		"IOS";
#else
		"PC";
#endif
	payload["version"] = "1.0.0";
	payload["tipo"] = tipo ? tipo : "ERROR";
	payload["modo"] = isAdventureMode ? "NPC" : (dInfo.isInDuel ? "PVP" : (dInfo.isInLobby ? "LOBBY" : "MENU"));
	payload["senal"] = senal ? senal : "";
	payload["ultimoMsg"] = g_aniTelLastMsg;
	payload["ultimaCarta"] = g_aniTelLastCard.load();
	std::string crumbs;
	uint32_t total = g_aniTelIdx.load();
	uint32_t count = total < static_cast<uint32_t>(kAniTelRingSize) ? total : static_cast<uint32_t>(kAniTelRingSize);
	uint32_t start = total - count;
	for(uint32_t i = 0; i < count; ++i) {
		const char* item = g_aniTelRing[(start + i) % kAniTelRingSize];
		if(item[0]) {
			if(!crumbs.empty()) crumbs += " | ";
			crumbs += item;
		}
	}
	payload["breadcrumbs"] = crumbs;
	payload["detalle"] = detalle ? detalle : "";
	AniSendTelemetryAsync(std::move(payload));
}

}

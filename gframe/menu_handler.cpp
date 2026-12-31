#include "config.h"
#include "client_updater.h"
#include "game_config.h"
#include "menu_handler.h"
#include "netserver.h"
#include "duelclient.h"
#include "deck_manager.h"
#include "replay_mode.h"
#include "single_mode.h"
#include "image_manager.h"
#include "game.h"
#include "server_lobby.h"
#include "utils_gui.h"
#include "CGUIFileSelectListBox/CGUIFileSelectListBox.h"
#include "CGUITTFont/CGUITTFont.h"
#include <IrrlichtDevice.h>
#include <IGUIEnvironment.h>
#include <IGUIButton.h>
#include <IGUICheckBox.h>
#include <IGUIComboBox.h>
#include <IGUIContextMenu.h>
#include <IGUIEditBox.h>
#include <IGUIScrollBar.h>
#include <IGUIStaticText.h>
#include <IGUITabControl.h>
#include <IGUITable.h>
#include <IGUIWindow.h>
#include "address.h"
#include "fmt.h"

namespace ygo {

static void UpdateDeck() {
	gGameConfig->lastdeck = mainGame->cbDeckSelect->getItem(mainGame->cbDeckSelect->getSelected());
	const auto& deck = mainGame->deckBuilder.GetCurrentDeck();
	uint8_t deckbuf[0xf000];
	auto* pdeck = deckbuf;
	static constexpr auto max_deck_size = sizeof(deckbuf) / sizeof(uint32_t) - 2;
	const auto totsize = deck.main.size() + deck.extra.size() + deck.side.size();
	if(totsize > max_deck_size)
		return;
	BufferIO::Write<uint32_t>(pdeck, static_cast<uint32_t>(deck.main.size() + deck.extra.size()));
	BufferIO::Write<uint32_t>(pdeck, static_cast<uint32_t>(deck.side.size()));
	for(const auto& pcard : deck.main)
		BufferIO::Write<uint32_t>(pdeck, pcard->code);
	for(const auto& pcard : deck.extra)
		BufferIO::Write<uint32_t>(pdeck, pcard->code);
	for(const auto& pcard : deck.side)
		BufferIO::Write<uint32_t>(pdeck, pcard->code);
	DuelClient::SendBufferToServer(CTOS_UPDATE_DECK, deckbuf, pdeck - deckbuf);
	gdeckManager->sent_deck = mainGame->deckBuilder.GetCurrentDeck();
}
static void LoadReplay() {
	auto& replay = ReplayMode::cur_replay;
	if(std::exchange(open_file, false)) {
		bool res = replay.OpenReplay(open_file_name);
		if(!res || (replay.IsOldReplayMode() && (!mainGame->coreloaded || !replay.CanBePlayedInOldMode())))
			return;
	} else {
		const auto& list = mainGame->lstReplayList;
		const auto selected = list->getSelected();
		if(selected == -1)
			return;
		const auto path = Utils::ToPathString(list->getListItem(selected, true));
		if(!replay.OpenReplay(path) || (replay.IsOldReplayMode() && (!mainGame->coreloaded || !replay.CanBePlayedInOldMode())))
			return;
	}
	if(mainGame->chkYrp->isChecked() && !replay.yrp)
		return;
	replay.Rewind();
	mainGame->ClearCardInfo();
	mainGame->mTopMenu->setVisible(false);
	mainGame->wCardImg->setVisible(true);
	mainGame->wInfos->setVisible(true);
	mainGame->wReplay->setVisible(true);
	mainGame->wReplayControl->setVisible(true);
	mainGame->btnReplayStart->setVisible(false);
	mainGame->btnReplayPause->setVisible(true);
	mainGame->btnReplayStep->setVisible(false);
	mainGame->btnReplayUndo->setVisible(false);
	mainGame->wPhase->setVisible(true);
	mainGame->dField.Clear();
	mainGame->wReplay->setVisible(false);
	mainGame->device->setEventReceiver(&mainGame->dField);
	int start_turn;
	try { start_turn = std::stoi(mainGame->ebRepStartTurn->getText());  }
	catch(...) { start_turn = 0; }
	if(start_turn == 1)
		start_turn = 0;
	ReplayMode::StartReplay(start_turn, (mainGame->chkYrp->isChecked() || replay.IsOldReplayMode()));
}
bool MenuHandler::OnEvent(const irr::SEvent& event) {
	bool stopPropagation = false;
	if(mainGame->dField.OnCommonEvent(event, stopPropagation))
		return stopPropagation;
	switch(event.EventType) {
	case irr::EET_GUI_EVENT: {
		irr::gui::IGUIElement* caller = event.GUIEvent.Caller;
		int id = caller->getID();
		if(mainGame->wRules->isVisible() && (id != BUTTON_RULE_OK && id != CHECKBOX_EXTRA_RULE && id != COMBOBOX_DUEL_RULE && id != EDITBOX_TEAM_COUNT))
			break;
		if(mainGame->wMessage->isVisible() && id != BUTTON_MSG_OK &&
		   prev_operation != ACTION_UPDATE_PROMPT
		   && prev_operation != ACTION_SHOW_CHANGELOG
		   && prev_operation != ACTION_ACKNOWLEDGE_HOST
#if EDOPRO_LINUX && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
		   && prev_operation != ACTION_TRY_WAYLAND
#endif
		   )
			break;
		if(mainGame->wQuery->isVisible() && id != BUTTON_YES && id != BUTTON_NO) {
			mainGame->wQuery->getParent()->bringToFront(mainGame->wQuery);
			break;
		}
		if(mainGame->wFileSave->isVisible() && id != BUTTON_FILE_SAVE && id != BUTTON_FILE_CANCEL) {
			mainGame->wFileSave->getParent()->bringToFront(mainGame->wFileSave);
			break;
		}
		switch(event.GUIEvent.EventType) {
		case irr::gui::EGET_ELEMENT_HOVERED: {
			// Set cursor to an I-Beam if hovering over an edit box
			if (event.GUIEvent.Caller->getType() == irr::gui::EGUIET_EDIT_BOX && event.GUIEvent.Caller->isEnabled())
			{
				GUIUtils::ChangeCursor(mainGame->device, irr::gui::ECI_IBEAM);
			}
			break;
		}
		case irr::gui::EGET_ELEMENT_LEFT: {
			// Set cursor to normal if left an edit box
			if (event.GUIEvent.Caller->getType() == irr::gui::EGUIET_EDIT_BOX && event.GUIEvent.Caller->isEnabled())
			{
				GUIUtils::ChangeCursor(mainGame->device, irr::gui::ECI_NORMAL);
			}
			break;
		}
		case irr::gui::EGET_EDITBOX_ENTER: {
			if(id == EDIT_LOGIN_PASS || id == EDIT_LOGIN_USER) {
				mainGame->SubmitLogin();
				return true;
			}
			break;
		}
		case irr::gui::EGET_BUTTON_CLICKED: {
			switch(id) {
			case BUTTON_LOGIN_SUBMIT: {
				mainGame->SubmitLogin();
				break;
			}
			case BUTTON_LOGIN_EXIT:
			case BUTTON_MODE_EXIT: {
				mainGame->device->closeDevice();
				break;
			}
			case BUTTON_ONLINE_MULTIPLAYER: {
				if(mainGame->isLoggedIn) mainGame->FetchUserInventoryAndDecks();
				mainGame->isHostingOnline = true;
				mainGame->HideElement(mainGame->wMainMenu);
				mainGame->ShowElement(mainGame->wRoomListPlaceholder);
				ServerLobby::RefreshRooms();
				break;
			}
			case BUTTON_LAN_REFRESH2: {
				ServerLobby::RefreshRooms();
				break;
			}
			case BUTTON_JOIN_HOST2: {
				if(wcslen(mainGame->ebNickNameOnline->getText()) <= 0) {
					mainGame->PopupMessage(gDataManager->GetSysString(1257), gDataManager->GetSysString(1256));
					break;
				}
				if(mainGame->roomListTable->getSelected() >= 0) {
					if(ServerLobby::JoinServer(false)) {
						mainGame->HideElement(mainGame->wRoomListPlaceholder);
					}
				}
				break;
			}
			case BUTTON_JOIN_CANCEL2: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				mainGame->wBtnSettings->setVisible(true);
				mainGame->wMainMenu->setVisible(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->ShowTopNavBar(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->FetchLobbyStatsAsync();
				break;
			}
			case BUTTON_ROOMPASSWORD_OK: {
				ServerLobby::JoinServer(false);
				break;
			}
			case BUTTON_ROOMPASSWORD_CANCEL: {
				mainGame->wRoomPassword->setVisible(false);
				mainGame->ShowElement(mainGame->wRoomListPlaceholder);
				break;
			}
			case BUTTON_ADVENTURE_MODE: {
				if(mainGame->isLoggedIn) mainGame->FetchUserInventoryAndDecks();
				mainGame->isAdventureMode = true;
				mainGame->mTopMenu->setVisible(false);
				mainGame->wBtnSettings->setVisible(false);
				mainGame->wMainMenu->setVisible(false);
				mainGame->wAdventureMode->setVisible(true);
				mainGame->ResizeAdventureMode();
				mainGame->RefreshAdventureMode();
				break;
			}
			case BUTTON_ADVENTURE_BACK: {
				DuelClient::StopClient();
				mainGame->isAdventureMode = false;
				if(mainGame->btnAdventureDuel)
					mainGame->btnAdventureDuel->setEnabled(true);
				if(mainGame->stAdventureNPCDeck)
					mainGame->stAdventureNPCDeck->setText(L"");
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				mainGame->mTopMenu->setVisible(false);
				mainGame->wBtnSettings->setVisible(true);
				mainGame->wMainMenu->setVisible(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->ShowTopNavBar(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->FetchLobbyStatsAsync();
				break;
			}
			case BUTTON_ADVENTURE_DUEL: {
				mainGame->StartAdventureDuel();
				break;
			}
			default: {
				if(id >= BUTTON_ADVENTURE_NPC_0 && id <= BUTTON_ADVENTURE_NPC_MAX) {
					mainGame->SelectAdventureNpc(id - BUTTON_ADVENTURE_NPC_0);
				} else if(id >= BUTTON_STORE_DON_0 && id <= BUTTON_STORE_DON_MAX) {
					int idx = id - BUTTON_STORE_DON_0;
					const wchar_t* pkgNames[5] = { L"Fragmento Dimensional (100 CD - $4.99 USD)", L"Cofre Dimensional (210 CD - $9.99 USD)", L"Orbe Legendario (550 CD - $24.99 USD)", L"Arqueta Imperial (1,150 CD - $49.99 USD)", L"B\u00F3veda del Fara\u00F3n (2,400 CD - $99.99 USD)" };
					mainGame->PopupMessage(L"Solicitar Cristales (CD)", epro::format(L"Paquete seleccionado:\n{}\n\nCompleta tu donaci\u00F3n oficial en:\nhttps://anidimension.online/tienda/donaciones", pkgNames[idx]));
				} else if(id >= BUTTON_STORE_AVA_SS_0 && id <= BUTTON_STORE_AVA_SS_MAX) {
					int slot = id - BUTTON_STORE_AVA_SS_0;
					int pos = mainGame->storeAvaPage * 10 + slot;
					if(pos >= 0 && pos < (int)mainGame->storeAvaFiltered.size())
						mainGame->RequestBuyAvatarIdx(mainGame->storeAvaFiltered[pos], false);
				} else if(id >= BUTTON_STORE_AVA_CD_0 && id <= BUTTON_STORE_AVA_CD_MAX) {
					int slot = id - BUTTON_STORE_AVA_CD_0;
					int pos = mainGame->storeAvaPage * 10 + slot;
					if(pos >= 0 && pos < (int)mainGame->storeAvaFiltered.size())
						mainGame->RequestBuyAvatarIdx(mainGame->storeAvaFiltered[pos], true);
				} else if(id >= BUTTON_STORE_AVA_PREVIEW_0 && id <= BUTTON_STORE_AVA_PREVIEW_MAX) {
					mainGame->OpenAvatarPreview(id - BUTTON_STORE_AVA_PREVIEW_0);
				} else if(id >= BUTTON_STORE_BST_SS_0 && id <= BUTTON_STORE_BST_SS_MAX) {
					int slot = id - BUTTON_STORE_BST_SS_0;
					int pos = mainGame->storeBstPage * 10 + slot;
					if(pos >= 0 && pos < (int)mainGame->storeBstFiltered.size())
						mainGame->RequestBuyBoosterIdx(mainGame->storeBstFiltered[pos], false);
				} else if(id >= BUTTON_STORE_BST_CD_0 && id <= BUTTON_STORE_BST_CD_MAX) {
					int slot = id - BUTTON_STORE_BST_CD_0;
					int pos = mainGame->storeBstPage * 10 + slot;
					if(pos >= 0 && pos < (int)mainGame->storeBstFiltered.size())
						mainGame->RequestBuyBoosterIdx(mainGame->storeBstFiltered[pos], true);
				} else if(id >= BUTTON_STORE_VIP_BUY_0 && id <= BUTTON_STORE_VIP_BUY_MAX) {
					mainGame->RequestBuyVipIdx(id - BUTTON_STORE_VIP_BUY_0);
				} else if(id >= BUTTON_ORBS_ATTR_0 && id <= BUTTON_ORBS_ATTR_MAX) {
					mainGame->selectedOrbAttr = id - BUTTON_ORBS_ATTR_0;
					mainGame->RefreshOrbsSelection();
				} else if(id >= BUTTON_ORBS_RAR_0 && id <= BUTTON_ORBS_RAR_MAX) {
					mainGame->selectedOrbRar = id - BUTTON_ORBS_RAR_0;
					mainGame->RefreshOrbsSelection();
				} else if(id >= BUTTON_STORE_PACK_BUY_0 && id <= BUTTON_STORE_PACK_BUY_MAX) {
					int slot = id - BUTTON_STORE_PACK_BUY_0;
					int pos = mainGame->storePackPage * 5 + slot;
					if(pos >= 0 && pos < (int)mainGame->storePackFiltered.size())
						mainGame->RequestBuyPackIdx(mainGame->storePackFiltered[pos], false);
				} else if(id >= BUTTON_STORE_PACK_BUY_CD_0 && id <= BUTTON_STORE_PACK_BUY_CD_MAX) {
					int slot = id - BUTTON_STORE_PACK_BUY_CD_0;
					int pos = mainGame->storePackPage * 5 + slot;
					if(pos >= 0 && pos < (int)mainGame->storePackFiltered.size())
						mainGame->RequestBuyPackIdx(mainGame->storePackFiltered[pos], true);
				} else if(id >= BUTTON_STORE_PACK_VIEW_0 && id <= BUTTON_STORE_PACK_VIEW_MAX) {
					int slot = id - BUTTON_STORE_PACK_VIEW_0;
					int pos = mainGame->storePackPage * 5 + slot;
					if(pos >= 0 && pos < (int)mainGame->storePackFiltered.size())
						mainGame->ViewPackCardsIdx(mainGame->storePackFiltered[pos]);
				} else if(id >= BUTTON_STORE_CARD_SS_0 && id <= BUTTON_STORE_CARD_SS_MAX) {
					int slot = id - BUTTON_STORE_CARD_SS_0;
					int pos = mainGame->storeCardPage * 14 + slot;
					if(pos >= 0 && pos < (int)mainGame->storeCardFiltered.size())
						mainGame->RequestBuyCardIdx(mainGame->storeCardFiltered[pos], false);
				} else if(id >= BUTTON_STORE_CARD_CD_0 && id <= BUTTON_STORE_CARD_CD_MAX) {
					int slot = id - BUTTON_STORE_CARD_CD_0;
					int pos = mainGame->storeCardPage * 14 + slot;
					if(pos >= 0 && pos < (int)mainGame->storeCardFiltered.size())
						mainGame->RequestBuyCardIdx(mainGame->storeCardFiltered[pos], true);
				} else if(id >= BUTTON_MAILBOX_ROW_CLAIM_0 && id <= BUTTON_MAILBOX_ROW_CLAIM_MAX) {
					mainGame->ResolveMailboxRow(id - BUTTON_MAILBOX_ROW_CLAIM_0, true);
				} else if(id >= BUTTON_ATTENDANCE_CLAIM_0 && id <= BUTTON_ATTENDANCE_CLAIM_MAX) {
					mainGame->ClaimAttendanceDay((id - BUTTON_ATTENDANCE_CLAIM_0) + 1);
				} else if(id >= BUTTON_MAILBOX_ROW_DISC_0 && id <= BUTTON_MAILBOX_ROW_DISC_MAX) {
					mainGame->ResolveMailboxRow(id - BUTTON_MAILBOX_ROW_DISC_0, false);
				} else if(id >= BUTTON_MY_AVA_ACTIVATE_0 && id <= BUTTON_MY_AVA_ACTIVATE_MAX) {
					mainGame->ActivateAvatarIdx(id - BUTTON_MY_AVA_ACTIVATE_0);
				} else if(id >= BUTTON_MEDAL_HIGHLIGHT_0 && id <= BUTTON_MEDAL_HIGHLIGHT_MAX) {
					mainGame->HighlightMedalIdx(id - BUTTON_MEDAL_HIGHLIGHT_0);
				} else if(id >= BUTTON_REPLAY_ROW_0 && id <= BUTTON_REPLAY_ROW_MAX) {
					mainGame->SelectReplayRow(mainGame->replayPage * 10 + (id - BUTTON_REPLAY_ROW_0));
				} else if(id == BUTTON_LOBBY_BANNER_PREV) {
					mainGame->SetLobbyBannerIndex(mainGame->lobbyBannerIndex - 1);
				} else if(id == BUTTON_LOBBY_BANNER_NEXT) {
					mainGame->SetLobbyBannerIndex(mainGame->lobbyBannerIndex + 1);
				}
				break;
			}
			case BUTTON_LOBBY_LOGS: {
				mainGame->OpenLobbyLogsModal();
				break;
			}
			case BUTTON_LOBBY_LOGS_CLOSE: {
				if(mainGame->wLobbyLogsModal) mainGame->wLobbyLogsModal->setVisible(false);
				break;
			}
			case BUTTON_DUEL_REWARD_CARD_PREV: {
				mainGame->SetDuelRewardCardIndex(mainGame->duelRewardCardIndex - 1);
					break;
			}
			case BUTTON_DUEL_REWARD_CARD_NEXT: {
				mainGame->SetDuelRewardCardIndex(mainGame->duelRewardCardIndex + 1);
				break;
			}
			case BUTTON_STORE_OPEN:
			case BUTTON_NAV_TIENDA: {
				mainGame->HideAllEcosystemScreens();
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_PROFILE_OPEN:
			case BUTTON_NAV_PERFIL: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				mainGame->OpenPlayerProfile();
				break;
			}
			case BUTTON_NAV_INICIO: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				mainGame->mTopMenu->setVisible(false);
				mainGame->wBtnSettings->setVisible(true);
				mainGame->wMainMenu->setVisible(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->ShowTopNavBar(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->FetchLobbyStatsAsync();
				break;
			}
			case BUTTON_NAV_DECK: {
				mainGame->isUnlimitedDeckMode = false;
				mainGame->currentRoomIsSinLimite = false;
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(false);
				if(mainGame->isLoggedIn) mainGame->FetchUserInventoryAndDecks();
				mainGame->RefreshDeck(mainGame->cbDBDecks);
				if(mainGame->cbDBDecks->getSelected() != -1) {
					mainGame->deckBuilder.SetCurrentDeckFromFile(Utils::ToPathString(mainGame->cbDBDecks->getItem(mainGame->cbDBDecks->getSelected())), true);
					mainGame->ebDeckname->setText(L"");
				}
				mainGame->HideElement(mainGame->wMainMenu);
				mainGame->deckBuilder.Initialize();
				mainGame->deckBuilder.StartFilter(true);
				break;
			}
			case BUTTON_QUICK_DUEL:
			case BUTTON_NAV_DUELOS: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				if(mainGame->isLoggedIn) mainGame->FetchUserInventoryAndDecks();
				mainGame->isHostingOnline = true;
				mainGame->ShowElement(mainGame->wRoomListPlaceholder);
				mainGame->ResizeRoomListScreen();
				ServerLobby::RefreshRooms();
				break;
			}
			case BUTTON_NAV_AVENTURA: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				if(mainGame->isLoggedIn) mainGame->FetchUserInventoryAndDecks();
				mainGame->isAdventureMode = true;
				mainGame->mTopMenu->setVisible(false);
				mainGame->wBtnSettings->setVisible(false);
				mainGame->wAdventureMode->setVisible(true);
				mainGame->ResizeAdventureMode();
				mainGame->RefreshAdventureMode();
				break;
			}
			case BUTTON_NAV_REPLAYS: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(true);
				if(mainGame->wMainMenu) mainGame->wMainMenu->setVisible(false);
				mainGame->stReplayInfo->setText(L"");
				mainGame->btnLoadReplay->setEnabled(false);
				mainGame->btnDeleteReplay->setEnabled(false);
				mainGame->btnRenameReplay->setEnabled(false);
				mainGame->btnExportDeck->setEnabled(false);
				mainGame->btnShareReplay->setEnabled(false);
				mainGame->ebRepStartTurn->setText(L"1");
				mainGame->chkYrp->setChecked(false);
				mainGame->chkYrp->setEnabled(false);
				mainGame->wReplay->setVisible(true);
				mainGame->wReplay->setEnabled(true);
				mainGame->ResizeEconomyScreens();
				mainGame->RefreshReplay();
				mainGame->env->getRootGUIElement()->bringToFront(mainGame->wReplay);
				mainGame->ShowTopNavBar(true);
				break;
			}
			case BUTTON_NAV_EVENTOS:
			case BUTTON_PROF_HUB_EVENTS: {
				mainGame->OpenEventsHub();
				break;
			}
			case BUTTON_NAV_CLAN:
			case BUTTON_PROF_HUB_CLANS: {
				mainGame->OpenClansMenu();
				break;
			}
			case BUTTON_NAV_TUTORIALES: {
				mainGame->OpenRankingMenu();
				break;
			}
			case BUTTON_RANKING_BACK: {
				if(mainGame->wRankingMenu) mainGame->wRankingMenu->setVisible(false);
				mainGame->mTopMenu->setVisible(false);
				mainGame->wBtnSettings->setVisible(true);
				mainGame->wMainMenu->setVisible(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->ShowTopNavBar(true);
				break;
			}
			case BUTTON_RANK_PVP_PREV: {
				if(mainGame->rankPvpPage > 0) { mainGame->rankPvpPage--; mainGame->RefreshRankingPvpPage(); }
				break;
			}
			case BUTTON_RANK_PVP_NEXT: {
				mainGame->rankPvpPage++; mainGame->RefreshRankingPvpPage();
				break;
			}
			case BUTTON_RANK_LVL_PREV: {
				if(mainGame->rankLvlPage > 0) { mainGame->rankLvlPage--; mainGame->RefreshRankingLvlPage(); }
				break;
			}
			case BUTTON_RANK_LVL_NEXT: {
				mainGame->rankLvlPage++; mainGame->RefreshRankingLvlPage();
				break;
			}
			case BUTTON_NAV_SALIR: {
				mainGame->LogoutToLogin();
				break;
			}
			case BUTTON_MAILBOX_OPEN: {
				mainGame->OpenMailbox(0);
				break;
			}
			case BUTTON_STORE_AVATARS: {
				mainGame->OpenStoreAvatars();
				break;
			}
			case BUTTON_STORE_BOOSTERS: {
				mainGame->OpenStoreBoosters();
				break;
			}
			case BUTTON_STORE_VIP: {
				mainGame->OpenStoreVip();
				break;
			}
			case BUTTON_STORE_CARDS: {
				mainGame->OpenStoreCards();
				break;
			}
			case BUTTON_STORE_PACKS: {
				mainGame->OpenStorePacks();
				break;
			}
			case BUTTON_STORE_BACK: {
				mainGame->OpenPlayerProfile();
				break;
			}
			case BUTTON_STORE_DONATIONS: {
				mainGame->OpenStoreDonations();
				break;
			}
			case BUTTON_STORE_DON_BACK: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_STORE_AVA_SEARCH: {
				mainGame->storeAvaPage = 0;
				mainGame->RefreshStoreAvatarsPage();
				break;
			}
			case BUTTON_STORE_AVA_PREV: {
				if(mainGame->storeAvaPage > 0) {
					mainGame->storeAvaPage--;
					mainGame->RefreshStoreAvatarsPage();
				}
				break;
			}
			case BUTTON_STORE_AVA_NEXT: {
				mainGame->storeAvaPage++;
				mainGame->RefreshStoreAvatarsPage();
				break;
			}
			case BUTTON_STORE_AVA_BACK: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_STORE_HUB_PREV: {
				if(mainGame->storeHubPage > 0) {
					mainGame->storeHubPage--;
					mainGame->RefreshStoreHubCards();
				}
				break;
			}
			case BUTTON_STORE_HUB_NEXT: {
				if(mainGame->storeHubPage < 1) {
					mainGame->storeHubPage++;
					mainGame->RefreshStoreHubCards();
				}
				break;
			}
			case BUTTON_STORE_BST_FILT_ALL:
			case BUTTON_STORE_BST_FILT_EXP:
			case BUTTON_STORE_BST_FILT_SS:
			case BUTTON_STORE_BST_FILT_LUCK: {
				mainGame->storeBstFilter = id - BUTTON_STORE_BST_FILT_ALL;
				mainGame->storeBstPage = 0;
				mainGame->RefreshStoreBoostersPage();
				break;
			}
			case BUTTON_STORE_BST_PREV: {
				if(mainGame->storeBstPage > 0) {
					mainGame->storeBstPage--;
					mainGame->RefreshStoreBoostersPage();
				}
				break;
			}
			case BUTTON_STORE_BST_NEXT: {
				mainGame->storeBstPage++;
				mainGame->RefreshStoreBoostersPage();
				break;
			}
			case BUTTON_STORE_BST_BACK: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_STORE_VIP_BACK: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_STORE_CARD_SEARCH: {
				mainGame->storeCardPage = 0;
				mainGame->RefreshStoreCardsPage();
				break;
			}
			case BUTTON_STORE_CARD_FILT_ALL:
			case BUTTON_STORE_CARD_FILT_SS:
			case BUTTON_STORE_CARD_FILT_CD: {
				mainGame->storeCardFilter = id - BUTTON_STORE_CARD_FILT_ALL;
				mainGame->storeCardPage = 0;
				mainGame->RefreshStoreCardsPage();
				break;
			}
			case BUTTON_STORE_CARD_PREV: {
				if(mainGame->storeCardPage > 0) {
					mainGame->storeCardPage--;
					mainGame->RefreshStoreCardsPage();
				}
				break;
			}
			case BUTTON_STORE_CARD_NEXT: {
				mainGame->storeCardPage++;
				mainGame->RefreshStoreCardsPage();
				break;
			}
			case BUTTON_STORE_CARD_BACK: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_STORE_PACK_SEARCH: {
				mainGame->storePackPage = 0;
				mainGame->RefreshStorePacksPage();
				break;
			}
			case BUTTON_STORE_PACK_PREV: {
				if(mainGame->storePackPage > 0) {
					mainGame->storePackPage--;
					mainGame->RefreshStorePacksPage();
				}
				break;
			}
			case BUTTON_STORE_PACK_NEXT: {
				mainGame->storePackPage++;
				mainGame->RefreshStorePacksPage();
				break;
			}
			case BUTTON_STORE_PACK_BACK: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_PACK_POOL_CLOSE: {
				if(mainGame->wPackPoolOverlay) mainGame->wPackPoolOverlay->setVisible(false);
				break;
			}
			case BUTTON_AVA_PREVIEW_CLOSE: {
				if(mainGame->wAvatarPreviewOverlay) mainGame->wAvatarPreviewOverlay->setVisible(false);
				break;
			}
			case BUTTON_PACK_REVEAL_CLOSE: {
				if(mainGame->wPackRevealOverlay) mainGame->wPackRevealOverlay->setVisible(false);
				break;
			}
			case BUTTON_PACK_POOL_PREV: {
				if(mainGame->packPoolPage > 0) {
					mainGame->packPoolPage--;
					mainGame->RefreshPackPoolPage();
				}
				break;
			}
			case BUTTON_PACK_POOL_NEXT: {
				mainGame->packPoolPage++;
				mainGame->RefreshPackPoolPage();
				break;
			}
			case BUTTON_PROF_HUB_STORE: {
				mainGame->OpenStoreMenu();
				break;
			}
			case BUTTON_PROF_HUB_INFO: {
				mainGame->OpenProfileInfo();
				break;
			}
			case BUTTON_PROF_HUB_MAILBOX: {
				mainGame->OpenMailbox(1);
				break;
			}
			case BUTTON_PROF_HUB_MEDALS: {
				mainGame->OpenProfileMedals();
				break;
			}
			case BUTTON_PROF_HUB_AVATARS: {
				mainGame->OpenProfileAvatars();
				break;
			}
			case BUTTON_PROF_HUB_DECKS: {
				mainGame->HideAllEcosystemScreens();
				mainGame->ShowTopNavBar(false);
				// Trigger standard Deck Edit entry
				irr::SEvent ev;
				ev.EventType = irr::EET_GUI_EVENT;
				ev.GUIEvent.EventType = irr::gui::EGET_BUTTON_CLICKED;
				ev.GUIEvent.Caller = mainGame->btnDeckEdit;
				mainGame->menuHandler.OnEvent(ev);
				break;
			}
			case BUTTON_PROF_INFO_BACK:
			case BUTTON_PROF_MEDALS_BACK:
			case BUTTON_PROF_AVATARS_BACK:
			case BUTTON_CLAN_BACK: {
				if(mainGame->wMyAvaHelpModal) mainGame->wMyAvaHelpModal->setVisible(false);
				mainGame->OpenPlayerProfile();
				break;
			}
			case BUTTON_MY_AVA_HELP: {
				mainGame->ShowScreenHelpModal(
					L"REGLAS DE ESCALAMIENTO PROGRESIVO",
					L"Escalamiento Progresivo de Estad\u00EDsticas:\n\n"
					L"Para mantener un crecimiento equilibrado en tu avatar activo, las mejoras dependen entre s\u00ED:\n\n"
					L"\u2022 Equilibrio EXP \u2194 StarShips:\n"
					L"  La diferencia entre tu total de EXP y StarShips no puede superar el 30% (m\u00E1ximo 300% en cada una).\n\n"
					L"\u2022 Desbloqueo de Luck (Santo Grial):\n"
					L"  Cada 3% conjunto en ambas estad\u00EDsticas (EXP y StarShips) desbloquea 1% m\u00E1ximo de Luck (hasta 100% Luck).\n\n"
					L"Activa tu mejor avatar estrat\u00E9gicamente seg\u00FAn el modo de juego y aprovecha las bonificaciones en duelos y recompensas."
				);
				break;
			}
			case BUTTON_STORE_HUB_HELP: {
				mainGame->ShowScreenHelpModal(
					L"TIENDA ANI DIMENSION",
					L"Bienvenido a la Tienda oficial de Ani Dimension.\n\n"
					L"\u2022 Donaciones & Cristales (CD): Adquiere Cristales Dimensionales para apoyar el servidor.\n"
					L"\u2022 Avatares y Potenciadores: Mejora tus bonificaciones de EXP, StarShips y Luck.\n"
					L"\u2022 Pases VIP: Membres\u00EDas de 7 d\u00EDas con bonos extra y drops adicionales.\n"
					L"\u2022 Sobres y Cartas: Expande tu colecci\u00F3n directamente en tu inventario."
				);
				break;
			}
			case BUTTON_STORE_DON_HELP: {
				mainGame->ShowScreenHelpModal(
					L"CRISTALES DIMENSIONALES (CD)",
					L"Adquiere paquetes oficiales de Cristales Dimensionales (CD) para sustentar el servidor.\n\n"
					L"\u2022 Los CD te permiten comprar Pases VIP, Avatares especiales, Potenciadores y Sobres exclusivos.\n"
					L"\u2022 Selecciona el paquete deseado y sigue las instrucciones de solicitud para acreditar tu saldo."
				);
				break;
			}
			case BUTTON_STORE_AVA_HELP: {
				mainGame->ShowScreenHelpModal(
					L"TIENDA DE AVATARES",
					L"Colecciona avatares exclusivos con bonificaciones base de EXP, StarShips y Luck.\n\n"
					L"\u2022 Cada avatar comprado llega a tu Buz\u00F3n como personaje \u00FAnico.\n"
					L"\u2022 Toca la imagen de cualquier avatar para verlo en vista previa ampliada.\n"
					L"\u2022 L\u00EDmites m\u00E1ximos por avatar: 300% EXP \u2022 300% StarShips \u2022 100% Luck."
				);
				break;
			}
			case BUTTON_STORE_BST_HELP: {
				mainGame->ShowScreenHelpModal(
					L"POTENCIADORES DE AVATAR",
					L"Mejora las estad\u00EDsticas de tu avatar activo hasta los l\u00EDmites m\u00E1ximos.\n\n"
					L"\u2022 Los potenciadores llegan primero a tu Buz\u00F3n de Recompensas.\n"
					L"\u2022 Al reclamarlos desde el Buz\u00F3n, se aplican directamente al avatar que tengas activo.\n"
					L"\u2022 Usa los filtros superiores para ver potenciadores de EXP, StarShips o Luck."
				);
				break;
			}
			case BUTTON_STORE_VIP_HELP: {
				mainGame->ShowScreenHelpModal(
					L"PASES VIP SEMANALES (7 D\u00CDAS)",
					L"Membres\u00EDas de 7 d\u00EDas adquiribles con Cristales CD:\n\n"
					L"\u2022 Bronce, Plata, Oro y Platino: Aumentan tus bonificaciones de EXP, StarShips y Luck en duelos.\n"
					L"\u2022 Pase VIP Cazador: Si obtienes una carta tras ganar un duelo PvP o NPC, activa 70% de probabilidad de ganar una 2da carta y 50% de una 3ra carta."
				);
				break;
			}
			case BUTTON_STORE_CARD_HELP: {
				mainGame->ShowScreenHelpModal(
					L"TIENDA DE CARTAS INDIVIDUALES",
					L"Adquiere cartas espec\u00EDficas para completar tus estrategias y mazos.\n\n"
					L"\u2022 Cada carta comprada llega directamente a tu inventario (l\u00EDmite 1 copia por usuario en tienda).\n"
					L"\u2022 Puedes buscar por nombre o filtrar por moneda (StarShips / Cristales CD)."
				);
				break;
			}
			case BUTTON_STORE_PACK_HELP: {
				mainGame->ShowScreenHelpModal(
					L"SOBRES EXCLUSIVOS",
					L"Abre paquetes tem\u00E1ticos para expandir tu colecci\u00F3n de cartas.\n\n"
					L"\u2022 Cada sobre entrega 3 cartas aleatorias de su serie directamente a tu inventario.\n"
					L"\u2022 Puedes consultar el contenido posible de cada sobre antes de comprarlo."
				);
				break;
			}
			case BUTTON_PROFILE_HUB_HELP: {
				mainGame->ShowScreenHelpModal(
					L"PERFIL DEL DUELISTA",
					L"Desde aqu\u00ED gestionas toda tu informaci\u00F3n, recompensas y progreso en Ani Dimension:\n\n"
					L"\u2022 Informaci\u00F3n del Jugador, Medallas y Mis Avatares.\n"
					L"\u2022 Buz\u00F3n de Recompensas para reclamar compras y regalos.\n"
					L"\u2022 Eventos Especiales (Rompecabezas y Orbes de Esencia) y Clanes."
				);
				break;
			}
			case BUTTON_EVENTS_HUB_HELP: {
				mainGame->ShowScreenHelpModal(
					L"EVENTOS DE ANI DIMENSION",
					L"Participa en los eventos especiales del servidor y consigue recompensas exclusivas:\n\n"
					L"\u2022 Rompecabezas Mensual: Gana duelos PvP o NPC para reunir las 20 piezas, reclamar el Top 10 o canjear fichas por StarShips.\n"
					L"\u2022 Orbes de Esencia: Consigue orbes elementales al ganar duelos e interc\u00E1mbialos por cartas aleatorias de su mismo atributo y rareza."
				);
				break;
			}
			case BUTTON_ORBS_HELP: {
				mainGame->ShowScreenHelpModal(
					L"ORBES DE ESENCIA ELEMENTAL",
					L"Consigue Orbes Elementales al ganar duelos PvP o NPC mientras el evento est\u00E9 activo.\n\n"
					L"\u2022 Selecciona un atributo de orbe (Oscuridad, Luz, Tierra, Agua, Fuego, Viento, Divino, Magia o Trampa).\n"
					L"\u2022 Elige la rareza deseada (Com\u00FAn: 5, Rara: 12, Super Rara: 25, Ultra Rara: 50, Secreta: 100 Orbes) y presiona Intercambiar.\n"
					L"\u2022 La carta ganada llega al instante a tu inventario."
				);
				break;
			}
			case BUTTON_EVENTS_MENU_HELP: {
				mainGame->ShowScreenHelpModal(
					L"EVENTO ROMPECABEZAS MENSUAL",
					L"Completa el tablero de 20 piezas ganando duelos PvP o contra NPC.\n\n"
					L"\u2022 Los primeros 10 duelistas en completarlo pueden reclamar los premios del Top 10.\n"
					L"\u2022 Al finalizar el evento, puedes canjear tus piezas sobrantes por 100 StarShips cada una."
				);
				break;
			}
			case BUTTON_CLANS_HELP: {
				mainGame->ShowScreenHelpModal(
					L"CLANES DE ANI DIMENSION",
					L"\u00DAnete a un clan o crea el tuyo para competir junto a otros duelistas.\n\n"
					L"\u2022 Capacidad m\u00E1xima de 30 miembros por clan.\n"
					L"\u2022 Gana EXP de clan derrotando a otros jugadores en duelos PvP para subir el nivel y las bonificaciones del clan."
				);
				break;
			}
			case BUTTON_MAILBOX_HELP: {
				mainGame->ShowScreenHelpModal(
					L"BUZ\u00D3N DE RECOMPENSAS Y COMPRAS",
					L"Aqu\u00ED llegan tus avatares comprados, potenciadores, regalos de eventos y premios del Staff.\n\n"
					L"\u2022 Reclama tus avatares para agregarlos a Mis Avatares.\n"
					L"\u2022 Reclama tus potenciadores para aplicarlos directamente sobre tu avatar activo."
				);
				break;
			}
			case BUTTON_MY_AVA_HELP_CLOSE: {
				if(mainGame->wMyAvaHelpModal) {
					mainGame->wMyAvaHelpModal->setVisible(false);
				}
				break;
			}
			case BUTTON_EVENTS_HUB_BACK: {
				mainGame->HideAllEcosystemScreens();
				mainGame->wBtnSettings->setVisible(true);
				mainGame->wMainMenu->setVisible(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->ShowTopNavBar(true);
				mainGame->FetchLobbyStatsAsync();
				break;
			}
			case BUTTON_EVENTS_HUB_PUZZLE: {
				mainGame->OpenEventsMenu();
				break;
			}
			case BUTTON_EVENTS_HUB_ORBS: {
				mainGame->OpenOrbsEvent();
				break;
			}
			case BUTTON_EVENTS_HUB_ATTENDANCE: {
				mainGame->OpenAttendanceEvent();
				break;
			}
			case BUTTON_ATTENDANCE_BACK: {
				mainGame->OpenEventsHub();
				break;
			}
			case BUTTON_ATTENDANCE_HELP: {
				mainGame->ShowScreenHelpModal(
					L"DESAF\u00CDO DE 15 D\u00CDAS",
					L"Completa los duelos diarios contra NPCs y jugadores PvP del 1 al 28 de cada mes para reclamar StarShips, Orbes de Esencia, Cartas y Pase VIP.\n\n"
					L"\u2022 M\u00E1ximo 1 reclamo por d\u00EDa calendario.\n"
					L"\u2022 Todos los premios llegan directamente a tu Buz\u00F3n."
				);
				break;
			}
			case BUTTON_ROOM_LIST_HELP: {
				mainGame->ShowScreenHelpModal(
					L"SALAS DE DUELO ANI DIMENSION",
					L"Lobby multijugador online. Crea o \u00FAnete a salas de duelo PvP o partidas clasificatorias.\n\n"
					L"\u2022 Usa los filtros superiores para buscar salas por reglas, banlist o nombre.\n"
					L"\u2022 Selecciona una sala y pulsa Unirse, o crea la tuya con Crear Sala."
				);
				break;
			}
			case BUTTON_ORBS_BACK: {
				mainGame->OpenEventsHub();
				break;
			}
			case BUTTON_ORBS_EXCHANGE: {
				mainGame->ExchangeSelectedOrbs();
				break;
			}
			case BUTTON_EVENTS_BACK: {
				mainGame->OpenEventsHub();
				break;
			}
			case BUTTON_PROF_MEDAL_HIGHLIGHT: {
				mainGame->HighlightSelectedMedal();
				break;
			}
			case BUTTON_EVENTS_CLAIM_TOP: {
				mainGame->ClaimEventsTopReward();
				break;
			}
			case BUTTON_EVENTS_EXCHANGE: {
				mainGame->RequestExchangeEventPieces();
				break;
			}
			case BUTTON_CLAN_SEARCH: {
				mainGame->OpenClansMenu(mainGame->ebClanSearch ? mainGame->ebClanSearch->getText() : L"");
				break;
			}
			case BUTTON_CLAN_MY_CLAN: {
				if(mainGame->myClanId > 0) mainGame->OpenClanDetail(mainGame->myClanId);
				break;
			}
			case BUTTON_CLAN_CREATE_OPEN: {
				if(mainGame->pnlClanCreate) {
					mainGame->pnlClanCreate->setVisible(true);
					mainGame->env->getRootGUIElement()->bringToFront(mainGame->pnlClanCreate);
				}
				break;
			}
			case BUTTON_CLAN_CREATE_CANCEL: {
				if(mainGame->pnlClanCreate) mainGame->pnlClanCreate->setVisible(false);
				break;
			}
			case BUTTON_CLAN_CREATE_SUBMIT: {
				mainGame->SubmitCreateClan();
				break;
			}
			case BUTTON_CLAN_PREV_PAGE: {
				if(mainGame->clanPage > 0) {
					mainGame->clanPage--;
					mainGame->RefreshClansPage();
				}
				break;
			}
			case BUTTON_CLAN_NEXT_PAGE: {
				int totalP = std::max(1, ((int)mainGame->clanList.size() + 5) / 6);
				if(mainGame->clanPage + 1 < totalP) {
					mainGame->clanPage++;
					mainGame->RefreshClansPage();
				}
				break;
			}
			case BUTTON_CLAN_ROW_VIEW_0:
			case BUTTON_CLAN_ROW_VIEW_1:
			case BUTTON_CLAN_ROW_VIEW_2:
			case BUTTON_CLAN_ROW_VIEW_3:
			case BUTTON_CLAN_ROW_VIEW_4:
			case BUTTON_CLAN_ROW_VIEW_5: {
				int row = id - BUTTON_CLAN_ROW_VIEW_0;
				int idx = mainGame->clanPage * 6 + row;
				if(idx >= 0 && idx < (int)mainGame->clanList.size()) {
					mainGame->OpenClanDetail(mainGame->clanList[idx].id);
				}
				break;
			}
			case BUTTON_CLAN_ROW_REQ_0:
			case BUTTON_CLAN_ROW_REQ_1:
			case BUTTON_CLAN_ROW_REQ_2:
			case BUTTON_CLAN_ROW_REQ_3:
			case BUTTON_CLAN_ROW_REQ_4:
			case BUTTON_CLAN_ROW_REQ_5: {
				int row = id - BUTTON_CLAN_ROW_REQ_0;
				int idx = mainGame->clanPage * 6 + row;
				if(idx >= 0 && idx < (int)mainGame->clanList.size()) {
					mainGame->RequestJoinClanId(mainGame->clanList[idx].id);
				}
				break;
			}
			case BUTTON_CLAN_DETAIL_BACK: {
				mainGame->OpenClansMenu(mainGame->ebClanSearch ? mainGame->ebClanSearch->getText() : L"");
				break;
			}
			case BUTTON_CLAN_DETAIL_LEAVE: {
				mainGame->RequestLeaveMyClan();
				break;
			}
			case BUTTON_CLAN_DETAIL_REQUEST: {
				mainGame->RequestJoinClanId(mainGame->currentViewingClanId);
				break;
			}
			case BUTTON_CLAN_MEMBERS_PREV: {
				if(mainGame->clanMemberPage > 0) {
					mainGame->clanMemberPage--;
					mainGame->RefreshClanMembersPage();
				}
				break;
			}
			case BUTTON_CLAN_MEMBERS_NEXT: {
				int totalP = std::max(1, ((int)mainGame->clanMembers.size() + 5) / 6);
				if(mainGame->clanMemberPage + 1 < totalP) {
					mainGame->clanMemberPage++;
					mainGame->RefreshClanMembersPage();
				}
				break;
			}
			case BUTTON_CLAN_REQ_ACCEPT_0:
			case BUTTON_CLAN_REQ_ACCEPT_1:
			case BUTTON_CLAN_REQ_ACCEPT_2:
			case BUTTON_CLAN_REQ_ACCEPT_3: {
				int r = id - BUTTON_CLAN_REQ_ACCEPT_0;
				if(r >= 0 && r < (int)mainGame->clanRequests.size()) {
					mainGame->RespondClanRequestId(mainGame->clanRequests[r].id, true);
				}
				break;
			}
			case BUTTON_CLAN_REQ_REJECT_0:
			case BUTTON_CLAN_REQ_REJECT_1:
			case BUTTON_CLAN_REQ_REJECT_2:
			case BUTTON_CLAN_REQ_REJECT_3: {
				int r = id - BUTTON_CLAN_REQ_REJECT_0;
				if(r >= 0 && r < (int)mainGame->clanRequests.size()) {
					mainGame->RespondClanRequestId(mainGame->clanRequests[r].id, false);
				}
				break;
			}
			case BUTTON_CLAN_MEM_KICK_0:
			case BUTTON_CLAN_MEM_KICK_1:
			case BUTTON_CLAN_MEM_KICK_2:
			case BUTTON_CLAN_MEM_KICK_3:
			case BUTTON_CLAN_MEM_KICK_4:
			case BUTTON_CLAN_MEM_KICK_5: {
				int r = id - BUTTON_CLAN_MEM_KICK_0;
				int idx = mainGame->clanMemberPage * 6 + r;
				if(idx >= 0 && idx < (int)mainGame->clanMembers.size()) {
					mainGame->KickClanMember(mainGame->clanMembers[idx].usuarioId);
				}
				break;
			}
			case BUTTON_MY_AVA_PREV: {
				if(mainGame->myAvaPage > 0) {
					mainGame->myAvaPage--;
					mainGame->RefreshProfileAvatarsPage();
				}
				break;
			}
			case BUTTON_MY_AVA_NEXT: {
				mainGame->myAvaPage++;
				mainGame->RefreshProfileAvatarsPage();
				break;
			}
			case BUTTON_MEDALS_PREV: {
				if(mainGame->medalsPage > 0) {
					mainGame->medalsPage--;
					mainGame->RefreshProfileMedalsPage();
				}
				break;
			}
			case BUTTON_MEDALS_NEXT: {
				mainGame->medalsPage++;
				mainGame->RefreshProfileMedalsPage();
				break;
			}
			case BUTTON_PROFILE_MAILBOX: {
				mainGame->OpenMailbox(1);
				break;
			}
			case BUTTON_PROFILE_BACK: {
				mainGame->HideAllEcosystemScreens();
				mainGame->wBtnSettings->setVisible(true);
				mainGame->wMainMenu->setVisible(true);
				mainGame->ResizeMainMenuScreen();
				mainGame->ShowTopNavBar(true);
				mainGame->FetchLobbyStatsAsync();
				break;
			}
			case BUTTON_MAILBOX_PREV: {
				if(mainGame->mailboxPage > 0) {
					mainGame->mailboxPage--;
					mainGame->RefreshMailboxPage();
				}
				break;
			}
			case BUTTON_MAILBOX_NEXT: {
				mainGame->mailboxPage++;
				mainGame->RefreshMailboxPage();
				break;
			}
			case BUTTON_MAILBOX_BACK: {
				if(mainGame->wMailbox) mainGame->wMailbox->setVisible(false);
				if(mainGame->mailboxReturnTarget == 1) {
					mainGame->OpenPlayerProfile();
				} else {
					mainGame->mTopMenu->setVisible(false);
					mainGame->wBtnSettings->setVisible(true);
					mainGame->wMainMenu->setVisible(true);
				}
				break;
			}
			case BUTTON_CONFIRM_YES: {
				mainGame->ExecuteConfirmedPurchase();
				break;
			}
			case BUTTON_CONFIRM_NO: {
				mainGame->pendingConfirmType = 0;
				mainGame->pendingConfirmId = 0;
				if(mainGame->wConfirmPurchase) mainGame->wConfirmPurchase->setVisible(false);
				break;
			}
			case BUTTON_DUEL_REWARD_SAVE_REPLAY: {
				auto now = std::time(nullptr);
				auto rname = epro::format(L"{:%Y-%m-%d %H-%M-%S}", fmt::localtime(now));
				DuelClient::last_replay.SaveReplay(Utils::ToPathString(rname));
				if(mainGame->btnDuelRewardSaveReplay) {
					mainGame->btnDuelRewardSaveReplay->setText(L"REPETICION GUARDADA");
					mainGame->btnDuelRewardSaveReplay->setEnabled(false);
				}
				break;
			}
			case BUTTON_TRIVIA_CARD_0:
			case BUTTON_TRIVIA_CARD_1:
			case BUTTON_TRIVIA_CARD_2:
			case BUTTON_TRIVIA_CARD_3: {
				int idx = id - BUTTON_TRIVIA_CARD_0;
				if(idx >= 0 && idx < 4 && mainGame->triviaActive && mainGame->triviaRevealed && !mainGame->triviaSubmitting) {
					mainGame->SubmitTriviaAnswer(mainGame->triviaCardCodes[idx]);
				}
				break;
			}
			case BUTTON_DUEL_REWARD_ACCEPT: {
				if(mainGame->wDuelReward) mainGame->wDuelReward->setVisible(false);
				mainGame->pendingDuelReward.valid = false;
				if(mainGame->isAdventureMode && mainGame->wAdventureMode) {
					mainGame->wAdventureMode->setVisible(true);
					mainGame->ResizeAdventureMode();
					mainGame->btnAdventureDuel->setEnabled(true);
					mainGame->RefreshAdventureMode();
				} else if(mainGame->isHostingOnline && mainGame->wRoomListPlaceholder) {
					mainGame->ShowElement(mainGame->wRoomListPlaceholder);
					ServerLobby::RefreshRooms();
				} else if(mainGame->wLanWindow) {
					mainGame->ShowElement(mainGame->wLanWindow);
				}
				break;
			}
			case BUTTON_DUEL_REWARD_REMATCH: {
				if(mainGame->wDuelReward) mainGame->wDuelReward->setVisible(false);
				mainGame->pendingDuelReward.valid = false;
				if(mainGame->isAdventureMode) {
					if(mainGame->selectedAdventureBot >= 0) {
						if(mainGame->lstAdventureNPC) mainGame->lstAdventureNPC->setSelected(mainGame->selectedAdventureBot);
						if(mainGame->cbAdventureNPC) mainGame->cbAdventureNPC->setSelected(mainGame->selectedAdventureBot);
					}
					if(mainGame->btnAdventureDuel) mainGame->btnAdventureDuel->setEnabled(true);
					mainGame->StartAdventureDuel();
				}
				break;
			}
			case BUTTON_LAN_MODE: {
				mainGame->isAdventureMode = false;
				mainGame->isHostingOnline = false;
				mainGame->btnCreateHost->setEnabled(mainGame->coreloaded);
				mainGame->btnJoinHost->setEnabled(true);
				mainGame->btnJoinCancel->setEnabled(true);
				mainGame->HideElement(mainGame->wMainMenu);
				mainGame->ShowElement(mainGame->wLanWindow);
				break;
			}
			case BUTTON_JOIN_HOST: {
				try {
					const auto parsed = epro::Host::resolve(mainGame->ebJoinHost->getText(), mainGame->ebJoinPort->getText());
					gGameConfig->lasthost = mainGame->ebJoinHost->getText();
					gGameConfig->lastport = mainGame->ebJoinPort->getText();
					mainGame->dInfo.secret.pass = mainGame->ebJoinPass->getText();
					if(DuelClient::StartClient(parsed.address, parsed.port, 0, false)) {
						mainGame->btnCreateHost->setEnabled(false);
						mainGame->btnJoinHost->setEnabled(false);
						mainGame->btnJoinCancel->setEnabled(false);
					}
					break;
				}
				catch(...) {
					mainGame->PopupMessage(gDataManager->GetSysString(1412));
					break;
				}
			}
			case BUTTON_JOIN_CANCEL: {
				mainGame->HideElement(mainGame->wLanWindow);
				mainGame->ShowElement(mainGame->wMainMenu);
				break;
			}
			case BUTTON_LAN_REFRESH: {
				DuelClient::BeginRefreshHost();
				break;
			}
			case BUTTON_CREATE_HOST: {
				if (wcslen(mainGame->ebNickName->getText())) {
					mainGame->isHostingOnline = false;
					mainGame->btnHostConfirm->setEnabled(true);
					mainGame->btnHostCancel->setEnabled(true);
					mainGame->HideElement(mainGame->wLanWindow);
					mainGame->stHostPort->setVisible(true);
					mainGame->ebHostPort->setVisible(true);
					mainGame->stHostNotes->setVisible(false);
					mainGame->ebHostNotes->setVisible(false);
					mainGame->ShowElement(mainGame->wCreateHost);
				}
				break;
			}
			case BUTTON_CREATE_HOST2: {
				mainGame->isAdventureMode = false;
				mainGame->isHostingOnline = true;
				mainGame->btnHostConfirm->setEnabled(true);
				mainGame->btnHostCancel->setEnabled(true);
				mainGame->HideElement(mainGame->wRoomListPlaceholder);
				mainGame->stHostPort->setVisible(false);
				mainGame->ebHostPort->setVisible(false);
				mainGame->stHostNotes->setVisible(true);
				mainGame->ebHostNotes->setVisible(true);
				mainGame->ShowElement(mainGame->wCreateHost);
				break;
			}
			case BUTTON_RULE_CARDS: {
				mainGame->PopupElement(mainGame->wRules);
				break;
			}
			case BUTTON_RULE_OK: {
				mainGame->HideElement(mainGame->wRules);
				break;
			}
			case BUTTON_HOST_CONFIRM: {
				int t1 = 1, t2 = 1;
				try {
					if(mainGame->ebTeam1 && wcslen(mainGame->ebTeam1->getText())) t1 = std::stoi(mainGame->ebTeam1->getText());
					if(mainGame->ebTeam2 && wcslen(mainGame->ebTeam2->getText())) t2 = std::stoi(mainGame->ebTeam2->getText());
				} catch(...) {}
				if(t1 < 1 || t2 < 1 || t1 > 2 || t2 > 2) {
					mainGame->PopupMessage(L"M\u00E1ximo 2 jugadores por equipo (m\u00E1x. 2 vs 2).", L"Sala de Duelos");
					break;
				}
				DuelClient::is_local_host = false;
				if(mainGame->isHostingOnline) {
					ServerLobby::JoinServer(true);
				} else {
					uint16_t host_port;
					try {
						host_port = static_cast<uint16_t>(std::stoul(mainGame->ebHostPort->getText()));
					}
					catch(...) {
						break;
					}
					gGameConfig->gamename = mainGame->ebServerName->getText();
					gGameConfig->serverport = mainGame->ebHostPort->getText();
					mainGame->gBot.Refresh(gGameConfig->filterBot * (mainGame->cbDuelRule->getSelected() + 1), gGameConfig->lastBot);
					if(!NetServer::StartServer(host_port))
						break;
					const auto ip = 0x100007F; //127.0.0.1 in network byte order
					if(!DuelClient::StartClient({ &ip, epro::Address::INET }, host_port)) {
						NetServer::StopServer();
						break;
					}
					DuelClient::is_local_host = true;
					mainGame->btnHostConfirm->setEnabled(false);
					mainGame->btnHostCancel->setEnabled(false);
				}
				break;
			}
			case BUTTON_HOST_CANCEL: {
				if(DuelClient::IsConnected())
					break;
				mainGame->dInfo.isInLobby = false;
				mainGame->btnCreateHost->setEnabled(mainGame->coreloaded);
				mainGame->btnJoinHost->setEnabled(true);
				mainGame->btnJoinCancel->setEnabled(true);
				if(mainGame->wRules->isVisible())
					mainGame->HideElement(mainGame->wRules);
				mainGame->HideElement(mainGame->wCreateHost);
				if(mainGame->isHostingOnline) {
					mainGame->ShowElement(mainGame->wRoomListPlaceholder);
				} else {
					mainGame->ShowElement(mainGame->wLanWindow);
				}
				break;
			}
			case BUTTON_HP_DUELIST: {
				mainGame->cbDeckSelect->setEnabled(true);
				DuelClient::SendPacketToServer(CTOS_HS_TODUELIST);
				break;
			}
			case BUTTON_HP_OBSERVER: {
				DuelClient::SendPacketToServer(CTOS_HS_TOOBSERVER);
				break;
			}
			case BUTTON_HP_KICK: {
				CTOS_Kick csk;
				csk.pos = 0;
				while (csk.pos < 6 && mainGame->btnHostPrepKick[csk.pos] != caller)
					csk.pos++;
				DuelClient::SendPacketToServer(CTOS_HS_KICK, csk);
				break;
			}
			case BUTTON_HP_READY: {
				const auto selected = mainGame->cbDeckSelect->getSelected();
				if(selected == -1)
					break;
				if(!mainGame->deckBuilder.SetCurrentDeckFromFile(Utils::ToPathString(mainGame->cbDeckSelect->getItem(selected)), false,
																 mainGame->dInfo.HasFieldFlag(DUEL_EXTRA_DECK_RITUAL) ? RITUAL_LOCATION::EXTRA : RITUAL_LOCATION::MAIN))
					break;
				UpdateDeck();
				DuelClient::SendPacketToServer(CTOS_HS_READY);
				mainGame->cbDeckSelect->setEnabled(false);
				if(mainGame->dInfo.team1 + mainGame->dInfo.team2 > 2)
					mainGame->btnHostPrepDuelist->setEnabled(false);
				break;
			}
			case BUTTON_HP_NOTREADY: {
				DuelClient::SendPacketToServer(CTOS_HS_NOTREADY);
				mainGame->cbDeckSelect->setEnabled(true);
				if(mainGame->dInfo.team1 + mainGame->dInfo.team2 > 2)
					mainGame->btnHostPrepDuelist->setEnabled(true);
				break;
			}
			case BUTTON_HP_START: {
				DuelClient::SendPacketToServer(CTOS_HS_START);
				break;
			}
			case BUTTON_HP_CANCEL: {
				DuelClient::StopClient();
				mainGame->dInfo.isInLobby = false;
				mainGame->HideAllEcosystemScreens();
				mainGame->HideElement(mainGame->gBot.window);
				mainGame->wChat->setVisible(false);
				if(mainGame->isHostingOnline) {
					mainGame->ShowTopNavBar(true);
					mainGame->ShowElement(mainGame->wRoomListPlaceholder);
					mainGame->ResizeRoomListScreen();
					ServerLobby::RefreshRooms();
				} else {
					mainGame->ShowElement(mainGame->wLanWindow);
				}
				break;
			}
			case BUTTON_REPLAY_MODE: {
				if(mainGame->wMainMenu) mainGame->wMainMenu->setVisible(false);
				mainGame->ShowTopNavBar(true);
				mainGame->stReplayInfo->setText(L"");
				mainGame->btnLoadReplay->setEnabled(false);
				mainGame->btnDeleteReplay->setEnabled(false);
				mainGame->btnRenameReplay->setEnabled(false);
				mainGame->btnExportDeck->setEnabled(false);
				mainGame->btnShareReplay->setEnabled(false);
				mainGame->ebRepStartTurn->setText(L"1");
				mainGame->chkYrp->setChecked(false);
				mainGame->chkYrp->setEnabled(false);
				mainGame->wReplay->setVisible(true);
				mainGame->wReplay->setEnabled(true);
				mainGame->ResizeEconomyScreens();
				mainGame->RefreshReplay();
				mainGame->env->getRootGUIElement()->bringToFront(mainGame->wReplay);
				mainGame->ShowTopNavBar(true);
				break;
			}
			case BUTTON_SINGLE_MODE: {
				mainGame->HideElement(mainGame->wMainMenu);
				mainGame->stSinglePlayInfo->setText(L"");
				mainGame->btnLoadSinglePlay->setEnabled(false);
				mainGame->btnDeleteSinglePlay->setEnabled(false);
				mainGame->btnRenameSinglePlay->setEnabled(false);
				mainGame->btnOpenSinglePlay->setEnabled(false);
				mainGame->btnShareSinglePlay->setEnabled(false);
				mainGame->ShowElement(mainGame->wSinglePlay);
				mainGame->RefreshSingleplay();
				break;
			}
			case BUTTON_LOAD_REPLAY: {
				int sel = mainGame->lstReplayList->getSelected();
				if(sel >= 0 && mainGame->lstReplayList->isDirectory(sel)) {
					mainGame->lstReplayList->enterDirectory(sel);
					mainGame->RefreshReplay();
				} else {
					LoadReplay();
				}
				break;
			}
			case BUTTON_DELETE_REPLAY: {
				int sel = mainGame->lstReplayList->getSelected();
				if(sel == -1)
					break;
				std::lock_guard<epro::mutex> lock(mainGame->gMutex);
				mainGame->stQMessage->setText(epro::format(L"{}\n{}", mainGame->lstReplayList->getListItem(sel), gDataManager->GetSysString(1363)).data());
				mainGame->PopupElement(mainGame->wQuery);
				prev_operation = id;
				prev_sel = sel;
				break;
			}
			case BUTTON_RENAME_REPLAY: {
				int sel = mainGame->lstReplayList->getSelected();
				if(sel == -1)
					break;
				std::lock_guard<epro::mutex> lock(mainGame->gMutex);
				mainGame->PopupSaveWindow(gDataManager->GetSysString(1362), mainGame->lstReplayList->getListItem(sel), gDataManager->GetSysString(1342));
				prev_operation = id;
				prev_sel = sel;
				break;
			}
			case BUTTON_REPLAY_PREV: {
				if(mainGame->replayPage > 0) {
					mainGame->replayPage--;
					mainGame->UpdateReplayPageUI();
				}
				break;
			}
			case BUTTON_REPLAY_NEXT: {
				mainGame->replayPage++;
				mainGame->UpdateReplayPageUI();
				break;
			}
			case BUTTON_RENAME_SINGLEPLAY: {
				int sel = mainGame->lstSinglePlayList->getSelected();
				if(sel == -1)
					break;
				std::lock_guard<epro::mutex> lock(mainGame->gMutex);
				mainGame->PopupSaveWindow(gDataManager->GetSysString(1362), mainGame->lstSinglePlayList->getListItem(sel), gDataManager->GetSysString(1201));
				prev_operation = id;
				prev_sel = sel;
				break;
			}
			case BUTTON_CANCEL_REPLAY: {
				mainGame->wReplay->setVisible(false);
				mainGame->ResizeMainMenuScreen();
				mainGame->wMainMenu->setVisible(true);
				mainGame->env->getRootGUIElement()->bringToFront(mainGame->wMainMenu);
				mainGame->ShowTopNavBar(true);
				break;
			}
			case BUTTON_HP_AI_TOGGLE: {
				if (mainGame->gBot.window->isVisible()) {
					mainGame->HideElement(mainGame->gBot.window);
				}
				else {
					mainGame->ShowElement(mainGame->gBot.window);
				}
				break;
			}
			case BUTTON_HP_WA_PUBLISH: {
				mainGame->AnnounceRoomWhatsApp();
				break;
			}
			case BUTTON_BOT_ADD: {
				try {
					int port = std::stoi(gGameConfig->serverport);
					if(mainGame->gBot.LaunchSelected(port, mainGame->dInfo.secret.pass))
						break;
				} catch(...) {}
				mainGame->PopupMessage(gDataManager->GetSysString(12122).data());
				break;
			}
			case BUTTON_BOT_COPY_COMMAND: {
				try {
					int port = std::stoi(gGameConfig->serverport);
					const auto params = mainGame->gBot.GetParameters(port, mainGame->dInfo.secret.pass);
					if(params.size()) {
						Utils::OSOperator->copyToClipboard(mainGame->gBot.GetParameters(port, mainGame->dInfo.secret.pass).data());
						mainGame->stACMessage->setText(gDataManager->GetSysString(12121).data());
						mainGame->PopupElement(mainGame->wACMessage, 20);
					}
				} catch(...) {}
				break;
			}
			case BUTTON_EXPORT_DECK: {
				auto sanitize = [](epro::path_string text) {
					constexpr wchar_t chars[] = L"<>:\"/\\|?*";
					for(auto& forbid : chars)
						text.erase(std::remove(text.begin(), text.end(), forbid), text.end());
					return text;
				};
				if(!ReplayMode::cur_replay.IsExportable())
					break;
				const auto& players = ReplayMode::cur_replay.GetPlayerNames();
				if(players.empty())
					break;
				const auto& decks = ReplayMode::cur_replay.GetPlayerDecks();
				if(players.size() > decks.size())
					break;
				const auto replay_name = Utils::GetFileName(ReplayMode::cur_replay.GetReplayName());
				for(size_t i = 0; i < decks.size(); i++) {
					DeckManager::SaveDeck(epro::format(EPRO_TEXT("{} player{:02} {}"), replay_name, i, sanitize(Utils::ToPathString(players[i]))), decks[i].main_deck, decks[i].extra_deck, cardlist_type());
				}
				mainGame->stACMessage->setText(gDataManager->GetSysString(1367).data());
				mainGame->PopupElement(mainGame->wACMessage, 20);
				break;
			}
			case BUTTON_SHARE_REPLAY: {
				const auto& list = mainGame->lstReplayList;
				const auto selected = list->getSelected();
				if(selected != -1 && !list->isDirectory(selected)) {
					Utils::SystemOpen(Utils::ToPathString(list->getListItem(selected, true)), Utils::SHARE_FILE);
				}
				break;
			}
			case BUTTON_DELETE_SINGLEPLAY: {
				int sel = mainGame->lstSinglePlayList->getSelected();
				if(sel == -1)
					break;
				std::lock_guard<epro::mutex> lock(mainGame->gMutex);
				mainGame->stQMessage->setText(epro::format(L"{}\n{}", mainGame->lstSinglePlayList->getListItem(sel), gDataManager->GetSysString(1363)).data());
				mainGame->PopupElement(mainGame->wQuery);
				prev_operation = id;
				prev_sel = sel;
				break;
			}
			case BUTTON_SHARE_SINGLEPLAY: {
				const auto& list = mainGame->lstSinglePlayList;
				const auto selected = list->getSelected();
				if(selected != -1 && !list->isDirectory(selected)) {
					Utils::SystemOpen(Utils::ToPathString(list->getListItem(selected, true)), Utils::SHARE_FILE);
				}
				break;
			}
			case BUTTON_OPEN_SINGLEPLAY: {
				const auto& list = mainGame->lstSinglePlayList;
				const auto selected = list->getSelected();
				if(selected != -1 && !list->isDirectory(selected)) {
					Utils::SystemOpen(Utils::ToPathString(list->getListItem(selected, true)), Utils::OPEN_FILE);
				}
				break;
			}
			case BUTTON_LOAD_SINGLEPLAY: {
				const auto& list = mainGame->lstSinglePlayList;
				const auto selected = list->getSelected();
				if(list->isDirectory(selected))
					list->enterDirectory(selected);
				else {
					if(!open_file && (selected == -1))
						break;
					SingleMode::singleSignal.SetNoWait(false);
					SingleMode::DuelOptions opts;
					if(!open_file)
						opts.scriptName = BufferIO::EncodeUTF8(list->getListItem(selected, true));
					SingleMode::StartPlay(std::move(opts));
				}
				break;
			}
			case BUTTON_CANCEL_SINGLEPLAY: {
				if(mainGame->dInfo.isSingleMode)
					break;
				mainGame->HideElement(mainGame->wSinglePlay);
				mainGame->ShowElement(mainGame->wMainMenu);
				break;
			}
			case BUTTON_DECK_UNLIMITED_EDIT: {
				mainGame->OpenUnlimitedDeckEditor();
				break;
			}
			case BUTTON_DECK_EDIT: {
				mainGame->isUnlimitedDeckMode = false;
				mainGame->currentRoomIsSinLimite = false;
				if(mainGame->isLoggedIn) mainGame->FetchUserInventoryAndDecks();
				mainGame->RefreshDeck(mainGame->cbDBDecks);
				if(open_file && mainGame->deckBuilder.SetCurrentDeckFromFile(open_file_name, true)) {
					auto name = Utils::GetFileName(open_file_name);
					mainGame->ebDeckname->setText(Utils::ToUnicodeIfNeeded(name).data());
					mainGame->cbDBDecks->setSelected(-1);
					open_file = false;
				} else if(mainGame->cbDBDecks->getSelected() != -1) {
					mainGame->deckBuilder.SetCurrentDeckFromFile(Utils::ToPathString(mainGame->cbDBDecks->getItem(mainGame->cbDBDecks->getSelected())), true);
					mainGame->ebDeckname->setText(L"");
				}
				mainGame->HideElement(mainGame->wMainMenu);
				mainGame->deckBuilder.Initialize();
				mainGame->deckBuilder.StartFilter(true);
				break;
			}
			case BUTTON_MSG_OK: {
				mainGame->HideElement(mainGame->wMessage);
				break;
			}
			case BUTTON_YES: {
				mainGame->HideElement(mainGame->wQuery);
				switch(prev_operation) {
#if EDOPRO_LINUX && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
				case ACTION_TRY_WAYLAND: {
					gGameConfig->useWayland = 1;
					mainGame->SaveConfig();
					Utils::Reboot();
					break;
				}
#endif
				case BUTTON_DELETE_REPLAY: {
					if(Replay::DeleteReplay(Utils::ToPathString(mainGame->lstReplayList->getListItem(prev_sel, true)))) {
						mainGame->stReplayInfo->setText(L"");
						mainGame->RefreshReplay();
					}
					break;
				}
				case BUTTON_DELETE_SINGLEPLAY: {
					if(Utils::FileDelete(Utils::ToPathString(mainGame->lstSinglePlayList->getListItem(prev_sel, true)))) {
						mainGame->stSinglePlayInfo->setText(L"");
						mainGame->lstSinglePlayList->refreshList();
					}
					break;
				}
				case ACTION_UPDATE_PROMPT: {
					gClientUpdater->StartUpdate(Game::UpdateDownloadBar, mainGame);
					mainGame->HideElement(mainGame->wMainMenu);
					mainGame->PopupElement(mainGame->updateWindow);
					break;
				}
				case ACTION_SHOW_CHANGELOG: {
					Utils::SystemOpen(EPRO_TEXT("https://github.com/edo9300/edopro/releases"), Utils::OPEN_URL);
					break;
				}
				case ACTION_ACKNOWLEDGE_HOST: {
					DuelClient::JoinFromDiscord();
					break;
				}
				}
				prev_operation = 0;
				prev_sel = -1;
				break;
			}
			case BUTTON_NO: {
				switch(prev_operation) {
#if EDOPRO_LINUX && (IRRLICHT_VERSION_MAJOR==1 && IRRLICHT_VERSION_MINOR==9)
				case ACTION_TRY_WAYLAND:
					gGameConfig->useWayland = 0;
					mainGame->SaveConfig();
					break;
#endif
				case ACTION_UPDATE_PROMPT:
				case ACTION_SHOW_CHANGELOG:
					mainGame->wQuery->setRelativePosition(mainGame->ResizeWin(490, 200, 840, 340)); // from Game::OnResize
				default:
					break;
				}
				mainGame->HideElement(mainGame->wQuery);
				prev_operation = 0;
				prev_sel = -1;
				break;
			}
			case BUTTON_FILE_SAVE: {
				mainGame->HideElement(mainGame->wFileSave);
				irr::gui::CGUIFileSelectListBox* list = nullptr;
				if(prev_operation == BUTTON_RENAME_REPLAY)
					list = mainGame->lstReplayList;
				else if(prev_operation == BUTTON_RENAME_SINGLEPLAY)
					list = mainGame->lstSinglePlayList;
				if(list) {
					auto oldname = Utils::ToPathString(list->getListItem(prev_sel, true));
					auto oldpath = Utils::GetFilePath(oldname);
					auto extension = Utils::GetFileExtension(oldname, false);
					auto newname = Utils::ToPathString(mainGame->ebFileSaveName->getText());
					if(Utils::GetFileExtension(newname, false) != extension)
						newname.append(1, EPRO_TEXT('.')).append(extension);
					if(Utils::FileMove(oldname, oldpath + newname)) {
						if(prev_operation == BUTTON_RENAME_REPLAY)
							mainGame->RefreshReplay();
						else
							list->refreshList();
					}
					else
						mainGame->PopupMessage(gDataManager->GetSysString(1365));
				}
				prev_operation = 0;
				prev_sel = -1;
				break;
			}
			case BUTTON_FILE_CANCEL: {
				mainGame->HideElement(mainGame->wFileSave);
				prev_operation = 0;
				prev_sel = -1;
				break;
			}
			case BUTTON_FILTER_RELAY: {
				ServerLobby::FillOnlineRooms();
				break;
			}
			}
			break;
		}
		case irr::gui::EGET_LISTBOX_CHANGED: {
			switch(id) {
			case LISTBOX_LAN_HOST: {
				int sel = mainGame->lstHostList->getSelected();
				if(sel == -1)
					break;
				const auto& selection = DuelClient::hosts[sel];
				mainGame->ebJoinHost->setText(epro::to_wstring(selection.address).data());
				mainGame->ebJoinPort->setText(epro::to_wstring(selection.port).data());
				break;
			}
			case LISTBOX_ADVENTURE_NPC: {
				mainGame->UpdateAdventureNPCDisplay();
				break;
			}

			case LISTBOX_PROF_MEDALS: {
				if(mainGame->lstProfMedals) mainGame->SelectProfileMedal(mainGame->lstProfMedals->getSelected());
				break;
			}


			case LISTBOX_REPLAY_LIST: {
				int sel = mainGame->lstReplayList->getSelected();
				mainGame->stReplayInfo->setText(L"");
				mainGame->btnLoadReplay->setEnabled(false);
				mainGame->btnDeleteReplay->setEnabled(false);
				mainGame->btnRenameReplay->setEnabled(false);
				mainGame->btnExportDeck->setEnabled(false);
				mainGame->btnShareReplay->setEnabled(false);
				mainGame->btnLoadReplay->setText(gDataManager->GetSysString(1348).data());
				if(sel == -1)
					break;
				if(mainGame->lstReplayList->isDirectory(sel)) {
					mainGame->btnLoadReplay->setText(gDataManager->GetSysString(1359).data());
					mainGame->btnLoadReplay->setEnabled(true);
					break;
				}
				auto& replay = ReplayMode::cur_replay;
				const auto path = Utils::ToPathString(mainGame->lstReplayList->getListItem(sel, true));
				replay.OpenReplay(path);

				bool can_be_played = replay.CanBePlayedInStreamedMode() || (replay.CanBePlayedInOldMode() && mainGame->coreloaded);
				mainGame->btnLoadReplay->setEnabled(can_be_played);

				mainGame->btnDeleteReplay->setEnabled(true);
				mainGame->btnRenameReplay->setEnabled(true);
				mainGame->btnExportDeck->setEnabled(replay.IsExportable());
				mainGame->btnShareReplay->setEnabled(true);
				std::wstring repinfo;
				time_t curtime = replay.pheader.base.timestamp;
				repinfo.append(epro::format(L"{:%Y/%m/%d %H:%M:%S}\n", fmt::localtime(curtime)));
				const auto& names = replay.GetPlayerNames();
				for(int i = 0; i < replay.GetPlayersCount(0); i++) {
					repinfo.append(names[i] + L"\n");
				}
				repinfo.append(L"===VS===\n");
				for(int i = 0; i < replay.GetPlayersCount(1); i++) {
					repinfo.append(names[i + replay.GetPlayersCount(0)] + L"\n");
				}
				if(replay.GetTurnsCount())
					repinfo.append(epro::format(L"\n{}: {}", gDataManager->GetSysString(2009), replay.GetTurnsCount()));
				mainGame->ebRepStartTurn->setText(L"1");
				mainGame->stReplayInfo->setText(repinfo.data());
				mainGame->chkYrp->setChecked(false);
				mainGame->chkYrp->setEnabled(replay.HasPlayableYrp() && mainGame->coreloaded);
				break;
			}
			case LISTBOX_SINGLEPLAY_LIST: {
				mainGame->btnLoadSinglePlay->setEnabled(false);
				mainGame->btnDeleteSinglePlay->setEnabled(false);
				mainGame->btnRenameSinglePlay->setEnabled(false);
				mainGame->btnOpenSinglePlay->setEnabled(false);
				mainGame->btnShareSinglePlay->setEnabled(false);
				int sel = mainGame->lstSinglePlayList->getSelected();
				mainGame->stSinglePlayInfo->setText(L"");
				if(mainGame->lstSinglePlayList->isDirectory(sel)) {
					mainGame->btnLoadSinglePlay->setText(gDataManager->GetSysString(1359).data());
					mainGame->btnLoadSinglePlay->setEnabled(true);
					break;
				} else
					mainGame->btnLoadSinglePlay->setText(gDataManager->GetSysString(1357).data());
				if(sel == -1)
					break;
				mainGame->btnLoadSinglePlay->setEnabled(mainGame->coreloaded);
				mainGame->btnDeleteSinglePlay->setEnabled(true);
				mainGame->btnRenameSinglePlay->setEnabled(true);
				mainGame->btnOpenSinglePlay->setEnabled(true);
				mainGame->btnShareSinglePlay->setEnabled(true);
				const wchar_t* name = mainGame->lstSinglePlayList->getListItem(mainGame->lstSinglePlayList->getSelected(), true);
				mainGame->stSinglePlayInfo->setText(Utils::ReadPuzzleMessage(name).data());
				break;
			}
			}
			break;
		}
		case irr::gui::EGET_LISTBOX_SELECTED_AGAIN: {
			switch(id) {
			case LISTBOX_LAN_HOST: {
				int sel = mainGame->lstHostList->getSelected();
				if(sel == -1)
					break;
				try {
					const auto parsed = epro::Host::resolve(mainGame->ebJoinHost->getText(), mainGame->ebJoinPort->getText());
					gGameConfig->lasthost = mainGame->ebJoinHost->getText();
					gGameConfig->lastport = mainGame->ebJoinPort->getText();
					mainGame->dInfo.secret.pass = mainGame->ebJoinPass->getText();
					if(DuelClient::StartClient(parsed.address, parsed.port, 0, false)) {
						mainGame->btnCreateHost->setEnabled(false);
						mainGame->btnJoinHost->setEnabled(false);
						mainGame->btnJoinCancel->setEnabled(false);
					}
					break;
				}
				catch(...) {
					mainGame->PopupMessage(gDataManager->GetSysString(1412));
					break;
				}
			}
			case LISTBOX_REPLAY_LIST: {
				if(mainGame->lstReplayList->isDirectory(mainGame->lstReplayList->getSelected()))
					mainGame->lstReplayList->enterDirectory(mainGame->lstReplayList->getSelected());
				else
					LoadReplay();
				break;
			}
			case LISTBOX_SINGLEPLAY_LIST: {
				if(!mainGame->btnLoadSinglePlay->isEnabled())
					break;
				const auto& list = mainGame->lstSinglePlayList;
				const auto selected = list->getSelected();
				if(selected == -1)
					break;
				if(list->isDirectory(selected))
					list->enterDirectory(selected);
				else {
					SingleMode::singleSignal.SetNoWait(false);
					SingleMode::DuelOptions opts(BufferIO::EncodeUTF8(list->getListItem(selected, true)));
					SingleMode::StartPlay(std::move(opts));
				}
				break;
			}
			}
			break;
		}
		case irr::gui::EGET_CHECKBOX_CHANGED: {
			switch(id) {
			case CHECK_SHOW_LOCKED_ROOMS: {
				ServerLobby::FillOnlineRooms();
				break;
			}
			case CHECK_SHOW_ACTIVE_ROOMS: {
				ServerLobby::FillOnlineRooms();
				//atm the behaviour for locked rooms is the same, so no need to refresh
				//ServerLobby::RefreshRooms();
				break;
			}
			case CHECKBOX_HP_READY: {
				if(!caller->isEnabled())
					break;
				mainGame->env->setFocus(mainGame->wHostPrepare);
				if(static_cast<irr::gui::IGUICheckBox*>(caller)->isChecked()) {
					const auto selected = mainGame->cbDeckSelect->getSelected();
					if(selected == -1 ||
					   !mainGame->deckBuilder.SetCurrentDeckFromFile(
						   Utils::ToPathString(mainGame->cbDeckSelect->getItem(selected)), false,
						   mainGame->dInfo.HasFieldFlag(DUEL_EXTRA_DECK_RITUAL) ? RITUAL_LOCATION::EXTRA : RITUAL_LOCATION::MAIN)) {
						static_cast<irr::gui::IGUICheckBox*>(caller)->setChecked(false);
						break;
					}
					UpdateDeck();
					DuelClient::SendPacketToServer(CTOS_HS_READY);
					mainGame->cbDeckSelect->setEnabled(false);
					if(mainGame->dInfo.team1 + mainGame->dInfo.team2 > 2)
						mainGame->btnHostPrepDuelist->setEnabled(false);
				} else {
					DuelClient::SendPacketToServer(CTOS_HS_NOTREADY);
					mainGame->cbDeckSelect->setEnabled(true);
					if(mainGame->dInfo.team1 + mainGame->dInfo.team2 > 2)
						mainGame->btnHostPrepDuelist->setEnabled(true);
				}
				break;
			}
			case CHECKBOX_EXTRA_RULE: {
				mainGame->UpdateExtraRules();
				break;
			}
			case CHECKBOX_PZONE: {
				if(mainGame->chkCustomRules[3]->isChecked())
					mainGame->chkCustomRules[4]->setEnabled(true);
				else {
					mainGame->chkCustomRules[4]->setChecked(false);
					mainGame->chkCustomRules[4]->setEnabled(false);
				}
				break;
			}
			case TCG_SEGOC_NONPUBLIC: {
				const auto checked = static_cast<irr::gui::IGUICheckBox*>(caller)->isChecked();
				mainGame->chkTcgRulings->setChecked(checked);
				mainGame->chkCustomRules[TCG_SEGOC_NONPUBLIC - CHECKBOX_OBSOLETE]->setChecked(checked);
				if(checked)
					mainGame->duel_param |= DUEL_TCG_SEGOC_NONPUBLIC;
				else
					mainGame->duel_param &= ~DUEL_TCG_SEGOC_NONPUBLIC;
				break;
			}
			}
			break;
		}
		case irr::gui::EGET_EDITBOX_CHANGED: {
			switch(id) {
			case EDITBOX_PORT_BOX: {
				const wchar_t* text = caller->getText();
				wchar_t filtered[20];
				int j = 0;
				bool changed = false;
				for(int i = 0; text[i] && j < 19; i++) {
					if(text[i] >= L'0' && text[i]<= L'9') {
						filtered[j] = text[i];
						j++;
						changed = true;
					}
				}
				filtered[j] = 0;
				text = filtered;
				if(BufferIO::GetVal(text) > 65535) {
					text = L"65535";
					changed = true;
				}
				if(changed)
					caller->setText(text);
				break;
			}
			case EDITBOX_TEAM_COUNT: {
				auto elem = static_cast<irr::gui::IGUIEditBox*>(event.GUIEvent.Caller);
				auto min = (elem == mainGame->ebOnlineTeam1 || elem == mainGame->ebOnlineTeam2) ? L"0" : L"1";
				auto text = elem->getText();
				auto len = wcslen(text);
				if(len < 1)
					break;
				if(text[len - 1] < min[0] || text[len - 1] > L'3') {
					elem->setText(min);
					break;
				}
				wchar_t string[] = { text[len - 1], 0 };
				elem->setText(string);
				break;
			}
			case EDITBOX_NICKNAME: {
				auto elem = static_cast<irr::gui::IGUIEditBox*>(event.GUIEvent.Caller);
				auto target = (elem == mainGame->ebNickNameOnline) ? mainGame->ebNickName : mainGame->ebNickNameOnline;
				target->setText(elem->getText());
				break;
			}
			}
			if(caller->getParent() == mainGame->wRoomListPlaceholder)
				ServerLobby::FillOnlineRooms();
			break;
		}
		case irr::gui::EGET_TAB_CHANGED: {
			switch(id) {
			case TAB_CONTROL_CREATE_HOST: {
				auto elem = static_cast<irr::gui::IGUITabControl*>(event.GUIEvent.Caller);
				auto curTab = elem->getActiveTab();
				if(curTab == 0) {
					mainGame->UpdateDuelParam();
				} else {
					const auto tcg = mainGame->duel_param & DUEL_TCG_SEGOC_NONPUBLIC;
	#define CHECK(MR) case (MR - 1):{ mainGame->duel_param = DUEL_MODE_MR##MR; mainGame->forbiddentypes = DUEL_MODE_MR##MR##_FORB; break; }
					switch (mainGame->cbDuelRule->getSelected()) {
					CHECK(1)
					CHECK(2)
					CHECK(3)
					CHECK(4)
					CHECK(5)
					case 5:	{
						mainGame->duel_param = DUEL_MODE_SPEED;
						mainGame->forbiddentypes = 0;
						break;
					}
					case 6:	{
						mainGame->duel_param = DUEL_MODE_RUSH;
						mainGame->forbiddentypes = 0;
						break;
					}
					case 7:	{
						mainGame->duel_param = DUEL_MODE_GOAT;
						mainGame->forbiddentypes = DUEL_MODE_MR1_FORB;
						break;
					}
					}
	#undef CHECK
					mainGame->duel_param |= tcg;
					for (auto i = 0u; i < sizeofarr(mainGame->chkCustomRules); ++i) {
						bool set = false;
						if(i == 19)
							set = mainGame->duel_param & DUEL_USE_TRAPS_IN_NEW_CHAIN;
						else if(i == 20)
							set = mainGame->duel_param & DUEL_6_STEP_BATLLE_STEP;
						else if(i == 21)
							set = mainGame->duel_param & DUEL_TRIGGER_WHEN_PRIVATE_KNOWLEDGE;
						else if(i > 21)
							set = mainGame->duel_param & 0x100ULL << (i - 3);
						else
							set = mainGame->duel_param & 0x100ULL << i;
						mainGame->chkCustomRules[i]->setChecked(set);
						if(i == 3)
							mainGame->chkCustomRules[4]->setEnabled(set);
					}
					static constexpr uint32_t limits[]{ TYPE_FUSION, TYPE_SYNCHRO, TYPE_XYZ, TYPE_PENDULUM, TYPE_LINK };
					for (auto i = 0u; i < sizeofarr(mainGame->chkTypeLimit); ++i)
							mainGame->chkTypeLimit[i]->setChecked(mainGame->forbiddentypes & limits[i]);
				}
				break;
			}
			}
			break;
		}
		case irr::gui::EGET_COMBO_BOX_CHANGED: {
			switch (id) {
			case COMBOBOX_DUEL_RULE: {
				auto setDeckSizes = [&](const DeckSizes& size) {
					mainGame->ebMainMin->setText(epro::to_wstring<int>(size.main.min).data());
					mainGame->ebMainMax->setText(epro::to_wstring<int>(size.main.max).data());
					mainGame->ebExtraMin->setText(epro::to_wstring<int>(size.extra.min).data());
					mainGame->ebExtraMax->setText(epro::to_wstring<int>(size.extra.max).data());
					mainGame->ebSideMin->setText(epro::to_wstring<int>(size.side.min).data());
					mainGame->ebSideMax->setText(epro::to_wstring<int>(size.side.max).data());
				};
				static constexpr DeckSizes ocg_deck_sizes{ {40,60}, {0,15}, {0,15} };
				static constexpr DeckSizes rush_deck_sizes{ {40,60}, {0,15}, {0,15} };
				static constexpr DeckSizes speed_deck_sizes{ {20,30}, {0,6}, {0,6} };
				static constexpr DeckSizes goat_deck_sizes{ {40,60}, {0,999}, {0,15} };
				mainGame->chkTcgRulings->setChecked(false);
				auto combobox = static_cast<irr::gui::IGUIComboBox*>(event.GUIEvent.Caller);
#define CHECK(MR) case (MR - 1): { mainGame->duel_param = DUEL_MODE_MR##MR; mainGame->forbiddentypes = DUEL_MODE_MR##MR##_FORB;\
									setDeckSizes(ocg_deck_sizes); mainGame->ebStartHand->setText(L"5"); goto remove; }
				switch (combobox->getSelected()) {
				CHECK(1)
				CHECK(2)
				CHECK(3)
				CHECK(4)
				CHECK(5)
				case 5:	{
					mainGame->duel_param = DUEL_MODE_SPEED;
					setDeckSizes(speed_deck_sizes);
					mainGame->forbiddentypes = 0;
					mainGame->ebStartHand->setText(L"4");
					goto remove;
				}
				case 6:	{
					mainGame->duel_param = DUEL_MODE_RUSH;
					setDeckSizes(rush_deck_sizes);
					mainGame->forbiddentypes = 0;
					mainGame->ebStartHand->setText(L"4");
					goto remove;
				}
				case 7:	{
					mainGame->duel_param = DUEL_MODE_GOAT;
					setDeckSizes(goat_deck_sizes);
					mainGame->forbiddentypes = DUEL_MODE_MR1_FORB;
					mainGame->chkTcgRulings->setChecked(true);
					mainGame->ebStartHand->setText(L"5");
					goto remove;
				}
				default: break;
				remove:
				combobox->removeItem(8);
				mainGame->UpdateExtraRules();
				}
#undef CHECK
				for(auto i = 0u; i < sizeofarr(mainGame->chkCustomRules); ++i) {
					bool set = false;
					if(i == 19)
						set = mainGame->duel_param & DUEL_USE_TRAPS_IN_NEW_CHAIN;
					else if(i == 20)
						set = mainGame->duel_param & DUEL_6_STEP_BATLLE_STEP;
					else if(i == 21)
						set = mainGame->duel_param & DUEL_TRIGGER_WHEN_PRIVATE_KNOWLEDGE;
					else if(i > 21)
						set = mainGame->duel_param & 0x100ULL << (i - 3);
					else
						set = mainGame->duel_param & 0x100ULL << i;
					mainGame->chkCustomRules[i]->setChecked(set);
					if(i == 3)
						mainGame->chkCustomRules[4]->setEnabled(set);
				}
				static constexpr uint32_t limits[]{ TYPE_FUSION, TYPE_SYNCHRO, TYPE_XYZ, TYPE_PENDULUM, TYPE_LINK };
				for(auto i = 0u; i < sizeofarr(mainGame->chkTypeLimit); ++i)
					mainGame->chkTypeLimit[i]->setChecked(mainGame->forbiddentypes & limits[i]);
				break;
			}
			case COMBOBOX_BOT_DECK: {
				gGameConfig->lastBot = mainGame->gBot.CurrentIndex();
				mainGame->gBot.UpdateEngine();
				break;
			}
			case COMBOBOX_BOT_ENGINE: {
				mainGame->gBot.UpdateDescription();
				break;
			}
			case COMBOBOX_ADVENTURE_SERIES: {
				mainGame->OnAdventureSeriesChanged();
				break;
			}
			case COMBOBOX_ADVENTURE_ARC: {
				mainGame->OnAdventureArcChanged();
				break;
			}
			case COMBOBOX_ADVENTURE_NPC: {
				mainGame->UpdateAdventureNPCDisplay();
				break;
			}
			case COMBOBOX_ADVENTURE_DIFFICULTY: {
				mainGame->UpdateAdventureNPCDisplay();
				break;
			}
			case COMBOBOX_EVENTS_SELECT: {
				if(mainGame->cbEventsSelect) {
					int s = mainGame->cbEventsSelect->getSelected();
					if(s >= 0 && s < (int)mainGame->eventIds.size())
						mainGame->OpenEventsMenu(mainGame->eventIds[s]);
				}
				break;
			}
			case SERVER_CHOICE: {
				ServerLobby::RefreshRooms();
				return false;
			}
			default: break;
			}
			if(caller->getParent() == mainGame->wRoomListPlaceholder)
				ServerLobby::FillOnlineRooms();
			break;
		}
		case irr::gui::EGET_TABLE_SELECTED_AGAIN: {
			switch(id) {
			case TABLE_ROOMLIST: {
				if(wcslen(mainGame->ebNickNameOnline->getText()) <= 0) {
					mainGame->PopupMessage(gDataManager->GetSysString(1257), gDataManager->GetSysString(1256));
					break;
				}
				if(mainGame->roomListTable->getSelected() >= 0) {
					if(ServerLobby::JoinServer(false)) {
						mainGame->HideElement(mainGame->wRoomListPlaceholder);
					}
				}
				break;
			}
			}
			break;
		}
		default: break;
		}
		break;
	}
	case irr::EET_KEY_INPUT_EVENT: {
		switch(event.KeyInput.Key) {
		case irr::KEY_KEY_R: {
			if(!event.KeyInput.PressedDown && !mainGame->HasFocus(irr::gui::EGUIET_EDIT_BOX))
				mainGame->textFont->setTransparency(true);
			break;
		}
		case irr::KEY_ESCAPE: {
			if(!mainGame->HasFocus(irr::gui::EGUIET_EDIT_BOX))
				mainGame->device->minimizeWindow();
			break;
		}
		case irr::KEY_F5: {
			if(!event.KeyInput.PressedDown && mainGame->wRoomListPlaceholder->isVisible())
				ServerLobby::RefreshRooms();
			break;
		}
		default: break;
		}
		break;
	}
#if !EDOPRO_ANDROID && !EDOPRO_IOS
	case irr::EET_DROP_EVENT: {
		static std::wstring to_open_file;
		switch(event.DropEvent.DropType) {
			case irr::DROP_START: {
				to_open_file.clear();
				break;
			}
			case irr::DROP_FILE: {
				to_open_file = event.DropEvent.Text;
				break;
			}
			case irr::DROP_END:	{
				if(to_open_file.size()) {
					auto extension = Utils::GetFileExtension(to_open_file);
					bool isMenu = !mainGame->wSinglePlay->isVisible() && !mainGame->wReplay->isVisible();
					if(extension == L"ydk" && isMenu && mainGame->deckBuilder.SetCurrentDeckFromFile(Utils::ToPathString(to_open_file))) {
						mainGame->RefreshDeck(mainGame->cbDBDecks);
						auto name = Utils::GetFileName(to_open_file);
						mainGame->ebDeckname->setText(name.data());
						mainGame->cbDBDecks->setSelected(-1);
						mainGame->HideElement(mainGame->wMainMenu);
						mainGame->deckBuilder.Initialize();
						return true;
					} else if(mainGame->coreloaded && extension == L"lua" && !mainGame->wReplay->isVisible()) {
						open_file = true;
						open_file_name = Utils::ToPathString(to_open_file);
						if(!mainGame->wSinglePlay->isVisible())
							GUIUtils::ClickButton(mainGame->device, mainGame->btnSingleMode);
						GUIUtils::ClickButton(mainGame->device, mainGame->btnLoadSinglePlay);
						return true;
					} else if(mainGame->coreloaded && (extension == L"yrpx" || extension == L"yrp") && !mainGame->wSinglePlay->isVisible()) {
						open_file = true;
						open_file_name = Utils::ToPathString(to_open_file);
						if(!mainGame->wReplay->isVisible())
							GUIUtils::ClickButton(mainGame->device, mainGame->btnReplayMode);
						GUIUtils::ClickButton(mainGame->device, mainGame->btnLoadReplay);
						return true;
					} else if(extension == L"pem" || extension == L"cer" || extension == L"crt") {
						gGameConfig->override_ssl_certificate_path = BufferIO::EncodeUTF8(to_open_file);
					}
					to_open_file.clear();
				}
				break;
			}
			default: break;
		}
		break;
	}
#endif
	default: break;
	}
	return false;
}

template<typename T>
static void Synchronize(const T& range, irr::gui::IGUICheckBox* elem) {
	auto checked = elem->isChecked();
	for(auto i = range.first; i != range.second; ++i)
		static_cast<irr::gui::IGUICheckBox*>(i->second)->setChecked(checked);
}
template<typename T>
static void Synchronize(const T& range, irr::gui::IGUIScrollBar* elem) {
	auto position = elem->getPos();
	for(auto i = range.first; i != range.second; ++i)
		static_cast<irr::gui::IGUIScrollBar*>(i->second)->setPos(position);
}

void MenuHandler::SynchronizeElement(irr::gui::IGUIElement* elem) const {
	const auto range = synchronized_elements.equal_range(elem->getID());
	if(range.first == range.second)
		return;
	switch(elem->getType()) {
	case irr::gui::EGUIET_CHECK_BOX:
		return Synchronize(range, static_cast<irr::gui::IGUICheckBox*>(elem));
	case irr::gui::EGUIET_SCROLL_BAR:
		return Synchronize(range, static_cast<irr::gui::IGUIScrollBar*>(elem));
	default:
		return;
	}
}

}

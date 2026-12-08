/**
 * @file    lw_core.c
 * @author  pesek
 * @date    27. 10. 2026
 * @brief   LoRaWAN stack state: NVM context, LWABP / TEST mode, ABP activation.
 *
 * The API is documented in lw_core.h.
 */

#include <string.h>

#include "main.h"
#include "eeprom_wrapper.h"
#include "LoRaMac.h"
#include "LmHandler.h"
#include "NvmDataMgmt.h"
#include "lora_app.h"
#include "test_rf.h"
#include "flash_if.h"
#include "stm32_timer.h"

#include "lw_core.h"
#include "lw_link.h"

/** All NVM context groups (LORAMAC_NVM_NOTIFY_FLAG_CRYPTO .. LORAMAC_NVM_NOTIFY_FLAG_CLASS_B). */
#define LW_NVM_ALL_GROUPS   0x7FU

/** lw_nvm_changed() does not store (lw_nvm_defer()). */
static bool nvm_defer = false;
/** Result of the last flash write in lw_nvm_write(). */
static bool nvm_write_ok = true;
/** lw_nvm_read() was called by the last LmHandlerConfigure(). */
static bool nvm_read_called = false;
/** Join confirm received, see lw_join_confirm(). */
static volatile bool join_confirmed = false;

LW_Status_t lw_nvm_get(LoRaMacNvmData_t** nvm){
	MibRequestConfirm_t mib;
	mib.Type = MIB_NVM_CTXS;
	if (LoRaMacMibGetRequestConfirm(&mib) != LORAMAC_STATUS_OK){
		DEBUG_PRINTF("Cannot read NVM context\r\n");
		return LW_ERROR;
	}
	*nvm = mib.Param.Contexts;
	return LW_OK;
}

LW_Status_t lw_nvm_store(void){
	LmHandlerErrorStatus_t ret;

	if (lw_mode_get() != 0U){
		DEBUG_PRINTF("TEST mode, cannot store NVM context\r\n");
		return LW_ERROR;
	}
	/* LoRaMacIsBusy(), not LmHandlerIsBusy(): the latter starts a join when not activated.
	   During a confirmed lw_send() NbTrans holds the retry count: it must not be stored */
	if (LoRaMacIsBusy() || lw_tx_in_progress()){
		DEBUG_PRINTF("LoRaMac busy, cannot store NVM context\r\n");
		return LW_BUSY_ERROR;
	}

	nvm_write_ok = true;
	ret = LmHandlerNvmDataStore();     /* halts LoRaMac, stores, restarts it */
	if (ret == LORAMAC_HANDLER_NVM_DATA_UP_TO_DATE){
		DEBUG_PRINTF("NVM context not changed, nothing to store\r\n");
		return LW_OK;
	}
	if ((ret != LORAMAC_HANDLER_SUCCESS) || !nvm_write_ok){
		/* the stack has cleared its change flags: the next store writes everything */
		NvmDataMgmtEvent(LW_NVM_ALL_GROUPS);
		DEBUG_PRINTF("NVM context store failed\r\n");
		return LW_ERROR;
	}
	DEBUG_PRINTF("NVM context stored\r\n");
	return LW_OK;
}

LW_Status_t lw_nvm_store_all(void){
	NvmDataMgmtEvent(LW_NVM_ALL_GROUPS);
	return lw_nvm_store();
}

LW_Status_t lw_nvm_changed(void){
	if (nvm_defer){
		return LW_OK;
	}
	return lw_nvm_store();
}

void lw_nvm_defer(bool defer){
	nvm_defer = defer;
}

void lw_nvm_write(const void *nvm, uint32_t nvm_size){
	/* FLASH_IF_Write() reads the page, erases it, programs and verifies it */
	nvm_write_ok = (FLASH_IF_Write(LW_NVM_ADDR, nvm, nvm_size) == FLASH_IF_OK);
	if (!nvm_write_ok){
		DEBUG_PRINTF("NVM context flash write failed\r\n");
	}
}

void lw_nvm_read(void *nvm, uint32_t nvm_size){
	nvm_read_called = true;
	(void)FLASH_IF_Read(nvm, LW_NVM_ADDR, nvm_size);
}

bool lw_ctx_from_ram(void){
	return !nvm_read_called;
}

void lw_nvm_save_for_reset(void){
	MibRequestConfirm_t mib;

	if (lw_nvm_store() == LW_OK){
		/* flash is up to date: clear the RAM copy, the next boot restores from flash like a power cycle */
		mib.Type = MIB_NVM_BKP_CTXS;
		if ((LoRaMacMibGetRequestConfirm(&mib) == LORAMAC_STATUS_OK) && (mib.Param.BackupContexts != NULL)){
			memset(mib.Param.BackupContexts, 0, sizeof(LoRaMacNvmData_t));
		}
		return;
	}
	if (lw_mode_get() != 0U){
		/* TEST: the RAM copy holds the context from TEST entry */
		return;
	}
	/* Store refused (busy) or failed: LoRaMacHalt() copies the current context (FCnt included) into the
	   RAM copy, the next boot restores it from there and stores it. NbTrans back to REPT first */
	DEBUG_PRINTF("NVM context kept in RAM for the reset\r\n");
	lw_tx_abort();
	(void)LmHandlerHalt();
}

bool lw_is_activated(void){
	return LmHandlerJoinStatus() == LORAMAC_HANDLER_SET;
}

void lw_join_confirm(bool success){
	if (success){
		join_confirmed = true;
	}
}

LW_Status_t lw_activate(void){
	UTIL_TIMER_Time_t start;

	if (lw_is_activated()){
		return LW_OK;
	}
	if (lw_mode_get() != 0U){
		DEBUG_PRINTF("TEST mode, cannot activate ABP\r\n");
		return LW_ERROR;
	}
	DEBUG_PRINTF("Activating ABP\r\n");
	join_confirmed = false;
	LoRaWAN_StartAbp();
	/* The confirm comes from LoRaMacProcess() after the 10 ms ABP pending timer. LoRaMacIsBusy() turns
	   false already in the timer IRQ, before the confirm (and its default class request) is processed */
	start = UTIL_TIMER_GetCurrentTime();
	while (!join_confirmed && (UTIL_TIMER_GetElapsedTime(start) < LW_ACTIVATE_TIMEOUT_MS)){
		LmHandlerProcess();
	}
	if (!join_confirmed || !lw_is_activated()){
		DEBUG_PRINTF("ABP activation failed\r\n");
		return LW_ERROR;
	}
	return LW_OK;
}

LW_Status_t lw_mode_set(uint8_t mode){
	if (mode == 0U){
		DEBUG_PRINTF("Setting mode LWABP\r\n");
		if (lw_mode_get() == 1U){
			/* TEST -> LWABP: radio test functions replaced the LoRaMac radio callbacks */
			TST_stop();
			LoRaWAN_Reconfigure();
		}
		/* LmHandlerConfigure() starts LoRaMac only for an activated restored context */
		if (LoRaMacIsStopped()){
			LoRaMacStart();     /* LoRaMac running = LWABP */
		}
		/* With a profile only the boot activates (auto_init_run()) */
		if (dev_state.init_phase == INIT_PHASE_NONE){
			return lw_activate();
		}
		if (!lw_is_activated()){
			DEBUG_PRINTF("Not activated: the profile is applied at the next boot\r\n");
		}
	}
	else if (mode == 1U){
		if (lw_mode_get() == 0U){
			/* LWABP -> TEST: stop LoRaMac, LmHandlerHalt() also refreshes the RAM copy
			of the NVM context used by LoRaWAN_Reconfigure(). LoRaMac stopped = TEST */
			if (LoRaMacIsBusy()){
				DEBUG_PRINTF("LoRaMac busy, cannot set mode TEST\r\n");
				return LW_BUSY_ERROR;
			}
			/* No store is possible in TEST: store now, so flash holds the FCnt progress (a power cycle
			   in TEST restores from flash) */
			(void)lw_nvm_store();
			DEBUG_PRINTF("Setting mode TEST\r\n");
			LmHandlerHalt();
			LoRaMacStop();
		}
	}
	else {
		DEBUG_PRINTF("Mode %u not supported\r\n", (unsigned int)mode);
		return LW_ERROR;
	}
	return LW_OK;
}

uint8_t lw_mode_get(void){
	return LoRaMacIsStopped() ? 1U : 0U;
}

LW_Status_t lw_abp_deactivate(void){
	MibRequestConfirm_t mib;

	if (lw_mode_get() != 0U){
		DEBUG_PRINTF("TEST mode, cannot deactivate ABP\r\n");
		return LW_ERROR;
	}
	if (LmHandlerJoinStatus() != LORAMAC_HANDLER_SET){
		DEBUG_PRINTF("ABP not activated, nothing to deactivate\r\n");
		return LW_OK;       /* not activated: nothing to do */
	}
	/* LoRaMacIsBusy(), not LmHandlerIsBusy(): the latter starts a join when not activated */
	if (LoRaMacIsBusy()){
		DEBUG_PRINTF("LoRaMac busy, cannot deactivate ABP\r\n");
		return LW_BUSY_ERROR;
	}
	DEBUG_PRINTF("Deactivating ABP\r\n");
	mib.Type = MIB_NETWORK_ACTIVATION;
	mib.Param.NetworkActivation = ACTIVATION_TYPE_NONE;
	if (LoRaMacMibSetRequestConfirm(&mib) != LORAMAC_STATUS_OK){
		DEBUG_PRINTF("ABP deactivation failed\r\n");
		return LW_ERROR;
	}
	return LW_OK;
}

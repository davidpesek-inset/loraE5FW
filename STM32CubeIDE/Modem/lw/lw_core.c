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
#include "LoRaMacClassB.h"       /* LoRaMacClassBResumeBeaconing(), LoRaMacClassBIs*Expected() */

#include "lw_core.h"
#include "lw_link.h"

/** All NVM context groups (LORAMAC_NVM_NOTIFY_FLAG_CRYPTO .. LORAMAC_NVM_NOTIFY_FLAG_CLASS_B). */
#define LW_NVM_ALL_GROUPS   0x7FU

/** lw_nvm_changed() does not store (lw_nvm_defer()). */
static bool nvm_defer = false;
/* The context size is fixed at build time (LoRaWAN version, region version, Class B, middleware update).
   If it outgrew a page, a store to page A would overwrite page B */
_Static_assert(sizeof(LoRaMacNvmData_t) <= LW_NVM_PAGE_SIZE, "NVM context larger than one flash page");

/** Current NVM page: 0 = LW_NVM_PAGE_A, 1 = LW_NVM_PAGE_B (lw_nvm_page_init()). */
static uint32_t nvm_page = 0U;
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
	/* The halt puts the radio to sleep: it would cut off a beacon acquisition, a beacon or a ping /
	   multicast slot reception. LoRaMacIsBusy() does not cover them (all false without Class B) */
	if (LoRaMacClassBIsBeaconExpected() || LoRaMacClassBIsPingExpected() || LoRaMacClassBIsMulticastExpected()){
		DEBUG_PRINTF("Class B RX window open, cannot store NVM context\r\n");
		return LW_BUSY_ERROR;
	}

	nvm_write_ok = true;
	ret = LmHandlerNvmDataStore();     /* halts LoRaMac, stores, restarts it */
	/* The halt (also when nothing was stored) stops Class B beaconing and puts the radio to sleep;
	   LoRaMacStart() restores neither */
	lw_mac_resume();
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

void lw_mac_resume(void){
	MibRequestConfirm_t mib;

	if ((lw_mode_get() != 0U) || LoRaMacIsBusy()){
		return;
	}
	/* Class B: the stack resumes beaconing itself only after the next uplink. No-op unless halted */
	LoRaMacClassBResumeBeaconing();

	mib.Type = MIB_DEVICE_CLASS;
	if ((LoRaMacMibGetRequestConfirm(&mib) != LORAMAC_STATUS_OK) || (mib.Param.Class != CLASS_C)){
		return;
	}
	/* Class C: LoRaMacStart() only marks the RxC slot, the radio stays asleep until the end of the next
	   LoRaMacProcess(). Setting the same RxC channel again makes the stack reopen continuous reception
	   (Radio.Sleep() + OpenContinuousRxCWindow(), only when activated). The context does not change */
	mib.Type = MIB_RXC_CHANNEL;
	if ((LoRaMacMibGetRequestConfirm(&mib) != LORAMAC_STATUS_OK) ||
		(LoRaMacMibSetRequestConfirm(&mib) != LORAMAC_STATUS_OK)){
		DEBUG_PRINTF("Class C reception not reopened\r\n");
	}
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

/** Flash address of NVM page @p page (0 = A, 1 = B). */
static void *nvm_page_addr(uint32_t page){
	return (page != 0U) ? LW_NVM_PAGE_B : LW_NVM_PAGE_A;
}

void lw_nvm_write(const void *nvm, uint32_t nvm_size){
	uint32_t other = nvm_page ^ 1U;

	nvm_write_ok = false;
	/* The other page: the current one stays complete until the switch below (power cut).
	   FLASH_IF_Write() reads the page, erases it, programs and verifies it */
	if (FLASH_IF_Write(nvm_page_addr(other), nvm, nvm_size) != FLASH_IF_OK){
		DEBUG_PRINTF("NVM context flash write failed\r\n");
		return;
	}
	if (ee_write(EE_VA_NVM_PAGE, other) != EE_OK){
		/* ee_write() can fail after the value was written (EE_CleanUp()): follow the EEPROM */
		DEBUG_PRINTF("NVM page switch failed\r\n");
		lw_nvm_page_init();
		return;
	}
	nvm_page = other;
	nvm_write_ok = true;
}

void lw_nvm_read(void *nvm, uint32_t nvm_size){
	nvm_read_called = true;
	(void)FLASH_IF_Read(nvm, nvm_page_addr(nvm_page), nvm_size);
}

void lw_nvm_page_init(void){
	uint32_t page = 0U;

	/* Missing (never switched, or EEPROM lost) = page A */
	nvm_page = ((EE_ReadVariable32bits(EE_VA_NVM_PAGE, &page) == EE_OK) && (page == 1U)) ? 1U : 0U;
}

const LoRaMacNvmData_t *lw_nvm_stored(void){
	return (const LoRaMacNvmData_t *)nvm_page_addr(nvm_page);
}

void lw_nvm_check(void){
	LoRaMacNvmData_t *nvm;
	const LoRaMacNvmData_t *stored;

	/* TEST, or an uplink started meanwhile (e.g. the stack's own empty frame after a confirmed downlink):
	   its end checks again */
	if ((lw_mode_get() != 0U) || LoRaMacIsBusy() || lw_tx_in_progress()){
		return;
	}
	if (lw_nvm_get(&nvm) != LW_OK){
		return;
	}
	stored = lw_nvm_stored();
	/* Configuration only: the other groups (FCnt, runtime state) change at every uplink */
	if ((nvm->MacGroup2.Crc32 == stored->MacGroup2.Crc32) &&
		(nvm->RegionGroup2.Crc32 == stored->RegionGroup2.Crc32) &&
		(nvm->MacGroup1.ChannelsTxPower == stored->MacGroup1.ChannelsTxPower)){
		return;
	}
	DEBUG_PRINTF("NVM configuration changed, storing\r\n");
	(void)lw_nvm_store();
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
	/* forceRejoin = true: with false LmHandlerJoin() skips the join request when a context was restored
	   (CtxRestoreDone, e.g. from the RAM copy) but is not activated. The ABP join does not reset FCnt or
	   the MAC parameters */
	LmHandlerJoin(ACTIVATION_TYPE_ABP, true);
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
		bool from_test = (lw_mode_get() == 1U);
		LW_Status_t ret;

		DEBUG_PRINTF("Setting mode LWABP\r\n");
		if (from_test){
			/* TEST -> LWABP: radio test functions replaced the LoRaMac radio callbacks */
			TST_stop();
			LoRaWAN_Reconfigure();
		}
		/* LmHandlerConfigure() starts LoRaMac only for an activated restored context */
		if (LoRaMacIsStopped()){
			LoRaMacStart();     /* LoRaMac running = LWABP */
		}
		/* Also with a profile: the profile apply at boot activates first too (no-op when activated) */
		ret = lw_activate();
		if (from_test){
			lw_mac_resume();    /* restored Class C: reception not open after the restart */
		}
		return ret;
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

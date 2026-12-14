/**
 * @file    auto_init.c
 * @author  pesek
 * @date    10. 11. 2026
 * @brief   Boot autoconfiguration of the modem from a configuration profile (init_config.h).
 *
 * The API is documented in auto_init.h.
 */

#include "main.h"                /* DEBUG_PRINTF */
#include "eeprom_wrapper.h"
#include "LoRaMac.h"
#include "LmHandler.h"
#include "lora_info.h"           /* LoraInfo_GetPtr: Class B compiled in */
#include "lora_at.h"             /* AT_PPRINTF */
#include "sys_app.h"             /* GetDevAddr */

#include "lw_core.h"
#include "lw_config.h"
#include "lw_link.h"
#include "auto_init.h"

/**
 * @brief Applies the NVM part of a profile to the stack (channels, ADR, power, RX delays, rept, class).
 *
 * The setters' stores are deferred by the caller. ADR before power: switching ADR on resets the power.
 * Class last.
 *
 * @param p Profile.
 * @return LW_OK, or the result of the first failing setter.
 */
static LW_Status_t profile_nvm_apply(const InitConfig_t *p);

/**
 * @brief Applies profile @p id at boot: ABP activation, NVM part, one store of the whole context,
 *        init_phase = INIT_PHASE_DONE.
 *
 * Any failure leaves init_phase INIT_PHASE_FIRST: the next boot applies the profile again.
 *
 * @param id Profile.
 * @retval LW_OK Applied and stored.
 * @retval other The failing step.
 */
static LW_Status_t profile_apply(uint8_t id);

void auto_init_run(void){
	bool applied = false;

	/* First, every boot: LmHandlerConfigure() resets DR, DC and NET. Before any activation, so the
	   ABP activation takes the EEPROM DR as the default DR */
	(void)lw_boot_apply();

	if ((dev_state.init_phase == INIT_PHASE_FIRST) ||
		((dev_state.init_phase == INIT_PHASE_DONE) && !lw_is_activated())){
		/* FIRST: after AT+PROFILE (or a failed apply). DONE but not activated: the last apply's store
		   did not reach the flash */
		/* applied only on success: a failed apply may not have stored, the RAM context below still must be */
		applied = (profile_apply(dev_state.profile_id) == LW_OK);
		if (!applied){
			DEBUG_PRINTF("Profile %u not applied, retried at the next boot\r\n", (unsigned int)dev_state.profile_id);
			/* DONE but not activated: report PENDING, not DONE (the retry happens in both phases) */
			if (dev_state.init_phase == INIT_PHASE_DONE){
				(void)eeprom_set_init_phase(INIT_PHASE_FIRST);
			}
		}
		profile_report();        /* the host waits for it after AT+PROFILE */
	}
	else if (dev_state.init_phase == INIT_PHASE_NONE){
		DEBUG_PRINTF("Modem not configured, waiting for AT+PROFILE\r\n");
	}
	else{
		DEBUG_PRINTF("Modem configured with profile %u\r\n", (unsigned int)dev_state.profile_id);
	}

	/* Context restored from the RAM copy (watchdog reset, or dev_reset() could not store, see
	   lw_nvm_save_for_reset()): flash may be older, write the context to flash */
	if (lw_ctx_from_ram() && !applied){
		DEBUG_PRINTF("NVM context restored from RAM, storing it\r\n");
		(void)lw_nvm_store_all();
	}

	/* A restored Class C context: LoRaMacStart() in LmHandlerConfigure() does not open the reception */
	lw_mac_resume();
}

LW_Status_t profile_check(uint8_t id){
	LoraInfo_t *info = LoraInfo_GetPtr();

	if (id >= PROFILE_COUNT){
		DEBUG_PRINTF("Profile %u does not exist\r\n", (unsigned int)id);
		return LW_PARAM_ERROR;
	}
	if ((profiles[id].nvm.class == CLASS_B) && ((info == NULL) || (info->ClassB == 0U))){
		DEBUG_PRINTF("Profile %u: Class B not compiled in\r\n", (unsigned int)id);
		return LW_PARAM_ERROR;
	}
	return LW_OK;
}

LW_Status_t profile_set(uint8_t id){
	uint32_t devaddr = 0U;
	uint32_t devaddr_uid = 0U;
	LW_Status_t ret;

	ret = profile_check(id);
	if (ret != LW_OK){
		return ret;
	}
	/* LoRaMacIsBusy(), not LmHandlerIsBusy(): the latter starts a join when not activated.
	   The store in dev_reset() must not be refused */
	if (LoRaMacIsBusy() || lw_tx_in_progress()){
		DEBUG_PRINTF("LoRaMac busy, cannot set profile\r\n");
		return LW_BUSY_ERROR;
	}
	/* The DevAddr must be set by AT. Without it LmHandlerConfigure() fills the empty DevAddr from the
	   chip UID (GetDevAddr(), sys_app.c) */
	GetDevAddr(&devaddr_uid);
	if ((LmHandlerGetDevAddr(&devaddr) != LORAMAC_HANDLER_SUCCESS) || (devaddr == 0U) ||
			(devaddr == devaddr_uid)){
		DEBUG_PRINTF("DevAddr not set, cannot set profile\r\n");
		return LW_ERROR;
	}

	DEBUG_PRINTF("Setting profile %u, applied after the reset\r\n", (unsigned int)id);
	if (eeprom_profile_write(id) != EE_OK){
		return LW_ERROR;
	}
	return LW_OK;
}

void profile_report(void){
	if (dev_state.init_phase == INIT_PHASE_NONE){
		AT_PPRINTF("+PROFILE: NONE\r\n");
	}
	else{
		AT_PPRINTF("+PROFILE: %u, %s\r\n", (unsigned int)dev_state.profile_id,
				(dev_state.init_phase == INIT_PHASE_DONE) ? "DONE" : "PENDING");
	}
}

static LW_Status_t profile_apply(uint8_t id){
	LW_Status_t ret;

	ret = profile_check(id);
	if (ret != LW_OK){
		return ret;
	}
	DEBUG_PRINTF("Applying profile %u\r\n", (unsigned int)id);
	/* keys and DevAddr come from the restored NVM context */
	ret = lw_activate();
	if (ret != LW_OK){
		return ret;
	}

	lw_nvm_defer(true);
	ret = profile_nvm_apply(&profiles[id]);
	lw_nvm_defer(false);
	if (ret != LW_OK){
		return ret;
	}

	/* One write of the whole context, also when the stack saw no change (activation included) */
	ret = lw_nvm_store_all();
	if (ret != LW_OK){
		return ret;
	}
	return (eeprom_set_init_phase(INIT_PHASE_DONE) == EE_OK) ? LW_OK : LW_ERROR;
}

static LW_Status_t profile_nvm_apply(const InitConfig_t *p){
	const NvmVars_t *nvm_ram = &p->nvm;
	const LwChData_t *ch;
	LW_Status_t ret;
	uint32_t i;

	for (i = 0U; i < INIT_CH_COUNT; i++){
		ch = &nvm_ram->ch[i];
		if (ch->freq != 0U){
			ret = lw_ch_set(i, ch->drmin, ch->drmax, ch->freq);
		}
		else{
			ret = lw_ch_disable(i);
		}
		if (ret != LW_OK){
			return ret;
		}
	}
	ret = lw_adr_set(nvm_ram->adr);
	if (ret != LW_OK){
		return ret;
	}
	ret = lw_power_set((long)nvm_ram->power, true);
	if (ret != LW_OK){
		return ret;
	}
	ret = lw_rx1Delay_set(nvm_ram->rx1Delay);
	if (ret != LW_OK){
		return ret;
	}
	ret = lw_rx2Delay_set(nvm_ram->rx2Delay);
	if (ret != LW_OK){
		return ret;
	}
	ret = lw_rept_set(nvm_ram->rept);
	if (ret != LW_OK){
		return ret;
	}
	/* Last: a Class B request queues a DeviceTimeReq and starts the beacon search */
	return lw_class_set(nvm_ram->class);
}

/**
 * @file    auto_init.h
 * @author  pesek
 * @date    10. 11. 2026
 * @brief   Boot autoconfiguration of the modem from a configuration profile (init_config.h).
 *
 * Configuration of a new module by the host:
 * 1. AT+ID=DevAddr, AT+KEY=NWKSKEY, AT+KEY=APPSKEY: set in the stack and stored in the NVM context.
 * 2. AT+PROFILE=<n>: profile_set() writes the profile's EEPROM part (init_phase INIT_PHASE_FIRST),
 *    the module answers "+PROFILE: <n>" and resets.
 * 3. Next boot (new baud rate and WDT already active): auto_init_run() activates ABP, applies the
 *    profile's NVM part, stores the context, sets INIT_PHASE_DONE and prints "+PROFILE: <n>, DONE"
 *    (or "+PROFILE: <n>, PENDING" when a step failed; the next boot tries again).
 */

#ifndef LORAWAN_APP_AUTO_INIT_H_
#define LORAWAN_APP_AUTO_INIT_H_

#include <stdint.h>

#include "lw_types.h"            /* LW_Status_t */

/**
 * @brief Configures the modem at boot.
 *
 * 1. lw_boot_apply() (DR, DC, NET from EEPROM; LmHandlerConfigure() resets them), before any activation.
 * 2. init_phase INIT_PHASE_FIRST, or INIT_PHASE_DONE with a restored context that is not activated:
 *    applies profile dev_state.profile_id: ABP activation with the keys and DevAddr of the restored
 *    context (lw_activate()), the NVM part (16 channels, freq 0 = disabled; ADR, power with FORCE,
 *    RX1 / RX2 delay, rept, class), one store of the whole context, init_phase INIT_PHASE_DONE.
 *    Then prints the status line (profile_report()). A failed step leaves INIT_PHASE_FIRST (from DONE
 *    it is set back to FIRST), so the line says PENDING and the next boot tries again.
 * 3. INIT_PHASE_NONE: nothing (AT-commands-only setup; AT+MODE=LWABP or the first send activates).
 *    INIT_PHASE_DONE with an activated context: nothing, no status line.
 * 4. Context restored from the RAM copy (watchdog reset, or a dev_reset() that could not store) and no
 *    successful apply: stores the whole context, flash may be older.
 *
 * The profile's EEPROM part needs no apply step: profile_set() stores it and the code reads it
 * from eeprom_vars (UART baud rate and WDT are set up at boot before this call).
 *
 * Call it once, after MX_LoRaWAN_Init() (and MX_IWDG_Init()), before the main loop. The activation
 * waits up to 1 s for the join confirm (runs LmHandlerProcess()), so not from a sequencer task.
 */
void auto_init_run(void);

/**
 * @brief Checks that profile @p id can be applied by this build.
 *
 * @param id Profile.
 * @retval LW_OK          Valid.
 * @retval LW_PARAM_ERROR No such profile, or Class B profile without Class B compiled in.
 */
LW_Status_t profile_check(uint8_t id);

/**
 * @brief Stores profile @p id for the next boot (AT+PROFILE=<id>).
 *
 * Writes the profile's EEPROM part and ID with init_phase = INIT_PHASE_FIRST
 * (eeprom_profile_write()). Applies nothing to the stack: the caller resets the module
 * (dev_reset()) and auto_init_run() applies the NVM part at the next boot. The profile replaces
 * all settings made before, also those made by AT commands.
 *
 * The DevAddr must be set by AT (not 0 and not the chip-UID default that LmHandlerConfigure() fills in,
 * GetDevAddr()); the keys are not checked. Also allowed in TEST mode: the reset leaves it.
 *
 * @param id Profile, below PROFILE_COUNT.
 * @retval LW_OK          Stored, reset the module.
 * @retval LW_PARAM_ERROR No such profile (profile_check()).
 * @retval LW_BUSY_ERROR  LoRaMac busy or an uplink in progress.
 * @retval LW_ERROR       DevAddr not set, or EEPROM write failed (init_phase
 *                        INIT_PHASE_NONE or unchanged: repeat the command).
 */
LW_Status_t profile_set(uint8_t id);

/**
 * @brief Prints the profile state (AT+PROFILE? and the boot status line after an apply).
 *
 * "+PROFILE: NONE", "+PROFILE: <n>, PENDING" (INIT_PHASE_FIRST: stored, apply at boot not done or
 * failed) or "+PROFILE: <n>, DONE".
 */
void profile_report(void);

#endif /* LORAWAN_APP_AUTO_INIT_H_ */

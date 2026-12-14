/**
 * @file    lw_core.h
 * @author  pesek
 * @date    30. 10. 2026
 * @brief   LoRaWAN stack state: NVM context, LWABP / TEST mode, ABP activation.
 */

#ifndef LORAWAN_APP_LW_CORE_H_
#define LORAWAN_APP_LW_CORE_H_

#include "lw_types.h"

/**
 * @brief Flash pages of the LoRaWAN NVM context (2 KB each), used alternately.
 *
 * A store writes the page that is not current, then switches the EEPROM variable EE_VA_NVM_PAGE to it:
 * a power cut during a store leaves the current page complete. Missing EE_VA_NVM_PAGE = page A.
 * The only definition: the store / restore callbacks in lora_app.c call lw_nvm_write() / lw_nvm_read().
 */
#define LW_NVM_PAGE_A           ((void *)0x0803F000UL)
#define LW_NVM_PAGE_B           ((void *)0x0803F800UL)
#define LW_NVM_PAGE_SIZE        2048U   /**< One flash page: the NVM context must fit (checked in lw_core.c). */

/** Longest wait for the ABP join confirm in lw_activate() [ms]. */
#define LW_ACTIVATE_TIMEOUT_MS  1000U

/**
 * @brief Gets a pointer to the LoRaMac NVM context (MIB_NVM_CTXS).
 *
 * The context holds the whole LoRaWAN state: keys, DevAddr, frame counters, channels,
 * DR, TX power, RX delays, NbTrans... Changes written through the pointer act immediately,
 * but they are stored in flash only by lw_nvm_store().
 *
 * @param[out] nvm Pointer to the NVM context (owned by LoRaMac, valid for the whole run).
 * @retval LW_OK    Success.
 * @retval LW_ERROR MIB request refused.
 */
LW_Status_t lw_nvm_get(LoRaMacNvmData_t** nvm);

/**
 * @brief Stores the LoRaWAN NVM context to flash, synchronously.
 *
 * The stack decides from its own change flags (group CRCs, LoRaMacHandleNvm()): an unchanged context
 * is not written (no flash erase) and counts as success. A write takes about 45 ms (page erase +
 * programming), the CPU stalls meanwhile.
 *
 * On a failure all context groups are marked as changed again (NvmDataMgmtEvent()), so the next store
 * writes everything. There is no automatic retry.
 *
 * The store halts and restarts LoRaMac (LmHandlerNvmDataStore()), also when nothing is written. The halt
 * stops Class B beaconing and puts the radio to sleep (Class C reception closed); the restart restores
 * neither: lw_mac_resume() runs right after the store, on every path.
 *
 * Refused while a Class B window is open (beacon acquisition, beacon, ping or multicast slot): the halt
 * would cut off the reception. A Class C downlink that arrives during the store is lost (not detectable).
 *
 * Not possible in TEST mode: NvmDataMgmtStoreEnd() would restart LoRaMac (LoRaMacStart()).
 *
 * @retval LW_OK         Stored, or nothing changed.
 * @retval LW_ERROR      TEST mode, or the store / flash write failed.
 * @retval LW_BUSY_ERROR LoRaMac busy, an lw_send() uplink in progress, or a Class B window open.
 */
LW_Status_t lw_nvm_store(void);

/**
 * @brief Returns LoRaMac to the reception state of its class after a halt or a restart.
 *
 * LoRaMacStart() (after LoRaMacHalt(), LmHandlerConfigure() or LoRaWAN_Reconfigure()) sets the MAC idle
 * but restores neither Class B beaconing nor Class C reception:
 * - Class B: LoRaMacClassBResumeBeaconing() (no-op unless beaconing was halted);
 * - Class C: reopens continuous reception (MIB_RXC_CHANNEL set to its current value; only when activated);
 * - Class A: nothing.
 *
 * Called by lw_nvm_store(), at the end of the boot (auto_init_run()) and by lw_mode_set(0) when leaving
 * TEST. Does nothing in TEST mode or while LoRaMac is busy (an RX1 / RX2 window would be cut off).
 */
void lw_mac_resume(void);

/**
 * @brief Marks all NVM context groups as changed, then stores (lw_nvm_store()).
 *
 * Writes the whole context also when the stack saw no change. Used by the profile apply at boot and
 * after a restore from the RAM copy (see lw_ctx_from_ram()).
 *
 * @return See lw_nvm_store().
 */
LW_Status_t lw_nvm_store_all(void);

/**
 * @brief Called by the NVM setters after a change: stores, unless stores are deferred.
 *
 * @return LW_OK while deferred, otherwise see lw_nvm_store().
 */
LW_Status_t lw_nvm_changed(void);

/**
 * @brief Defers the stores of lw_nvm_changed() (several setters, one store afterwards).
 *
 * @param defer true = lw_nvm_changed() does not store, false = stores again. The caller stores
 *              itself after switching it off.
 */
void lw_nvm_defer(bool defer);

/**
 * @brief Writes the NVM context to flash. Store callback of the stack (lora_app.c).
 *
 * Writes the page that is not current (#LW_NVM_PAGE_A / #LW_NVM_PAGE_B; FLASH_IF_Write() erases,
 * programs and verifies it), then switches EE_VA_NVM_PAGE to it. If the switch fails, the page index is
 * read back from the EEPROM (the value may have been written). The result is reported by lw_nvm_store().
 *
 * @param nvm      Context to write.
 * @param nvm_size Size [bytes].
 */
void lw_nvm_write(const void *nvm, uint32_t nvm_size);

/**
 * @brief Reads the NVM context from the current flash page. Restore callback of the stack (lora_app.c).
 *
 * LmHandlerConfigure() calls it only when the RAM copy of the context is not valid (see
 * lw_ctx_from_ram()).
 *
 * @param nvm      Destination.
 * @param nvm_size Size [bytes].
 */
void lw_nvm_read(void *nvm, uint32_t nvm_size);

/**
 * @brief Tells whether the last LmHandlerConfigure() restored the context from the RAM copy.
 *
 * True when lw_nvm_read() was not called: the stack used its RAM copy (watchdog reset, or a dev_reset()
 * that could not store, see lw_nvm_save_for_reset()). Meaningful at boot, before the next
 * LmHandlerConfigure() (TEST -> LWABP).
 *
 * @return true = restored from RAM, false = restored from flash (or nothing valid found).
 */
bool lw_ctx_from_ram(void);

/**
 * @brief Loads the current NVM page (EE_VA_NVM_PAGE) into RAM.
 *
 * Call before LmHandlerConfigure() (LoRaWAN_Init()): the restore from flash reads this page, and the
 * index must also be right when the stack restores from its RAM copy (lw_nvm_read() is then not called).
 */
void lw_nvm_page_init(void);

/**
 * @brief Gets the NVM context as stored in the current flash page (memory mapped, read only).
 *
 * @return Pointer to the current page (erased flash if nothing was ever stored).
 */
const LoRaMacNvmData_t *lw_nvm_stored(void);

/**
 * @brief Stores the NVM context when the network changed the configuration (MAC commands).
 *
 * Compares the stack's group CRCs of MacGroup2 (MAC parameters, class, ADR...) and RegionGroup2
 * (channels, mask), and the TX power index, with the current flash page; stores (lw_nvm_store()) when
 * they differ. LoRaMac updates the CRCs at the end of LoRaMacProcess(): call it after that, from a task
 * (lw_tx_finish()). Does nothing in TEST mode, while LoRaMac is busy or during an lw_send() uplink
 * (the end of that uplink checks again).
 */
void lw_nvm_check(void);

/**
 * @brief Saves the NVM context before a software reset (dev_reset()).
 *
 * The stack keeps a RAM copy of the context (MIB_NVM_BKP_CTXS) that survives a reset without power loss;
 * LmHandlerConfigure() restores from it before trying flash.
 * - Store OK (lw_nvm_store()): clears the RAM copy, the next boot restores from flash like a power cycle.
 * - LWABP, store refused (busy) or failed: aborts an lw_send() uplink in progress (lw_tx_abort()) and halts
 *   LoRaMac (LmHandlerHalt()), which copies the current context into the RAM copy. The next boot
 *   restores it from RAM and stores it to flash (auto_init_run()).
 * - TEST mode: keeps the RAM copy taken at TEST entry (lw_mode_set(1)); the next boot restores and
 *   stores it the same way.
 *
 * Leaves LoRaMac halted when the store was not possible: call it only right before the reset.
 */
void lw_nvm_save_for_reset(void);

/**
 * @brief Tells whether an ABP session is active.
 *
 * @return true = activated (LmHandlerJoinStatus() SET).
 */
bool lw_is_activated(void);

/**
 * @brief Activates ABP with the keys and DevAddr of the NVM context, and waits for the join confirm.
 *
 * Does nothing when already activated. Otherwise LmHandlerJoin(ABP, forceRejoin = true) and
 * LmHandlerProcess() until the join confirm, at most #LW_ACTIVATE_TIMEOUT_MS. The confirm sets the
 * stack's default class: waiting for it keeps a class set afterwards from being overwritten.
 *
 * Runs LmHandlerProcess() itself (not UTIL_SEQ_Run(), which could re-enter CMD_Process).
 *
 * @retval LW_OK    Activated.
 * @retval LW_ERROR TEST mode, or no join confirm.
 */
LW_Status_t lw_activate(void);

/**
 * @brief Join confirm of the stack (OnJoinRequest in lora_app.c), for lw_activate().
 *
 * @param success true = the activation succeeded.
 */
void lw_join_confirm(bool success);

/**
 * @brief Sets the working mode (AT+MODE).
 *
 * - 0 = LWABP: from TEST stops the radio test and reinitialises LoRaMac (LoRaWAN_Reconfigure()) and
 *   starts LoRaMac when it stays stopped, then activates ABP (lw_activate(), no-op when activated),
 *   with or without a profile; from TEST it then reopens Class C reception (lw_mac_resume()).
 * - 1 = TEST: stores the NVM context (an AT+RESET in TEST restores it from flash), then stops LoRaMac
 *   (LmHandlerHalt(), LoRaMacStop()); the radio is free for the RF tests. LmHandlerHalt() also
 *   refreshes the RAM copy of the NVM context used by LoRaWAN_Reconfigure().
 *
 * @param mode 0 = LWABP, 1 = TEST.
 * @retval LW_OK         Success (also when the mode does not change).
 * @retval LW_ERROR      Unknown mode, or the activation failed.
 * @retval LW_BUSY_ERROR LWABP -> TEST while LoRaMac is busy.
 */
LW_Status_t lw_mode_set(uint8_t mode);

/**
 * @brief Gets the working mode (AT+MODE) from the stack state.
 *
 * TEST mode = LoRaMac stopped (LoRaMacIsStopped()). LoRaMac runs in every LWABP state, also
 * when not activated: LoRaWAN_Init() starts it after LmHandlerConfigure(), lw_mode_set(0)
 * starts it when leaving TEST.
 *
 * @retval 0 LWABP.
 * @retval 1 TEST.
 */
uint8_t lw_mode_get(void);

/**
 * @brief Ends the ABP session in RAM (MIB_NETWORK_ACTIVATION = NONE).
 *
 * LmHandlerJoinStatus() then returns RESET, so the LmHandler setters refused after the activation
 * work again (LmHandlerSetKey, LmHandlerSetDevAddr, LmHandlerSetNetworkID, LmHandlerSetActiveRegion).
 * Activate again with lw_activate().
 *
 * Kept: keys, DevAddr, FCnt, channels, DR, TX power (the whole NVM context, only the activation changes).
 *
 * While deactivated:
 * - uplinks are refused (#LW_NOT_JOINED),
 * - LmHandlerIsBusy() would start a join by itself (not called by this application),
 * - an NVM store (lw_nvm_store(), dev_reset()) saves NONE: the module then boots not activated.
 *
 * @retval LW_OK         Deactivated, or not activated (nothing to do).
 * @retval LW_ERROR      TEST mode, or the MIB request was refused.
 * @retval LW_BUSY_ERROR LoRaMac busy.
 */
LW_Status_t lw_abp_deactivate(void);

#endif /* LORAWAN_APP_LW_CORE_H_ */

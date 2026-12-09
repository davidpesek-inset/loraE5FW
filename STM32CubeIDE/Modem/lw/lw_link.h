/**
 * @file    lw_link.h
 * @author  pesek
 * @date    30. 10. 2026
 * @brief   Uplink / downlink: sending, end of the uplink, received frames, uplink settings
 *          (FPort, confirmed retries, unconfirmed repetitions).
 */

#ifndef LORAWAN_APP_LW_LINK_H_
#define LORAWAN_APP_LW_LINK_H_

#include "lw_types.h"

/**
 * @brief Sets the default FPort (AT+PORT), stored in EEPROM.
 *
 * Used by the AT send commands. lw_send() takes the port as a parameter and does not use it.
 *
 * @param port FPort 1..223.
 * @retval LW_OK    Success.
 * @retval LW_ERROR EEPROM write failed.
 */
LW_Status_t lw_port_set(uint8_t port);

/**
 * @brief Sets the number of transmissions of a confirmed uplink (AT+RETRY), stored in EEPROM.
 *
 * Used by the AT send commands as the @p retry parameter of lw_send().
 *
 * @param retry Number of transmissions.
 * @retval LW_OK    Success.
 * @retval LW_ERROR EEPROM write failed.
 */
LW_Status_t lw_retry_set(uint8_t retry);

/**
 * @brief Sets the number of transmissions of an unconfirmed uplink (AT+REPT).
 *
 * Sets NbTrans (MIB_CHANNELS_NB_TRANS) in the LoRaWAN NVM context and stores it (lw_nvm_changed()).
 * With ADR on, the server (LinkADRReq NbRep) and the ADR backoff may change it.
 *
 * @param rept Number of transmissions 1..15 (1 = no repetition).
 * @retval LW_OK          Set and stored.
 * @retval LW_PARAM_ERROR Out of 1..15.
 * @retval LW_BUSY_ERROR  LoRaMac busy or an lw_send() uplink in progress
 *                        (a confirmed uplink holds the retry count in NbTrans).
 * @retval LW_ERROR       MIB request refused, or the store failed.
 */
LW_Status_t lw_rept_set(uint8_t rept);

/**
 * @brief Sends an uplink.
 *
 * The data are copied, the caller's buffer is free after the call.
 * - confirmed: @p retry = number of transmissions (< 1 -> 1, > 15 -> 15), used as NbTrans
 *   for this uplink only and restored in lw_tx_done().
 * - unconfirmed: NbTrans set by lw_rept_set(), @p retry is ignored.
 *
 * Not activated: the send is refused (#LW_NOT_JOINED). AT+MODE=LWABP (lw_mode_set(0)) or the profile
 * apply at boot activates the ABP session.
 *
 * @param port      FPort 1..223 (0 is refused).
 * @param data      Payload, may be NULL when @p size = 0.
 * @param size      Payload length, at most lw_send_max_size().
 * @param confirmed true = confirmed uplink.
 * @param retry     Transmissions of a confirmed uplink.
 * @retval LW_OK           Sent: the end is reported through the lw_set_tx_done_callback() callback.
 * @retval LW_ERROR        TEST mode.
 * @retval LW_PARAM_ERROR  Port 0, NULL data or size > 242.
 * @retval LW_BUSY_ERROR   LoRaMac busy or the previous lw_send() uplink not finished.
 * @retval LW_LENGTH_ERROR Payload too long for the current DR.
 * @retval LW_DUTYCYCLE    Duty cycle restriction.
 * @retval LW_NOT_JOINED   No active session.
 * @retval LW_NO_CHANNEL   No free channel (LBT) or another send error.
 * @note With any result other than LW_OK nothing was sent and no callback comes.
 */
LW_Status_t lw_send(uint8_t port, const uint8_t *data, uint8_t size, bool confirmed, uint8_t retry);

/**
 * @brief Maximum application payload of the next uplink.
 *
 * Depends on the current DR and on the pending MAC commands.
 *
 * @return Maximum payload length [bytes].
 */
uint8_t lw_send_max_size(void);

/**
 * @brief Tells whether an uplink sent by lw_send() is in progress.
 *
 * @return true from a successful lw_send() until lw_tx_finish() reports its end (Done).
 */
bool lw_tx_in_progress(void);

/**
 * @brief Forgets the lw_send() uplink in progress (before a reset, lw_nvm_save_for_reset()).
 *
 * Restores NbTrans (AT+REPT) after a confirmed uplink, as lw_tx_done() does, so the context saved for
 * the reset keeps REPT. Drops a result not reported yet. No callback is called. Does not stop the stack:
 * the caller halts LoRaMac.
 */
void lw_tx_abort(void);

/**
 * @brief End of an uplink, to be called from OnTxData (lora_app.c) for an MCPS confirm.
 *
 * Ends an uplink sent by lw_send(): restores NbTrans after a confirmed uplink and keeps the result for
 * lw_tx_finish(), which calls the #LW_TxDoneCb_t callback. lw_tx_in_progress() stays true until then.
 * Other events (MLME, uplinks not sent by lw_send()) are ignored.
 *
 * @param params TX parameters from LmHandler.
 */
void lw_tx_done(LmHandlerTxParams_t *params);

/**
 * @brief End of an uplink cycle, run as a sequencer task after OnTxData (CFG_SEQ_Task_LoRaStoreContextEvent).
 *
 * Runs after LoRaMacProcess() has finished the cycle: the downlink (OnRxData) is already reported and
 * the stack's group CRCs are updated. Order: ends the lw_send() uplink (lw_tx_in_progress() false),
 * stores network changes (lw_nvm_check()), then calls the #LW_TxDoneCb_t callback ("Done"): Done means
 * sent and saved. Also run after uplinks of the stack itself (check only).
 */
void lw_tx_finish(void);

/**
 * @brief Keeps the FCnt reserve S above the next uplink counter (EEPROM EE_VA_FCNT_RESERVE).
 *
 * S bounds every counter ever used. When the next counter + 1 >= S, writes S = next + 6 (one EEPROM write
 * per 5 uplinks). Called by lw_send() before the uplink and from OnTxData after every uplink, also those
 * the stack sends itself. After a power cut lw_fcnt_boot() continues from S: no counter is used twice.
 *
 * @retval LW_OK    S is high enough.
 * @retval LW_ERROR EEPROM write failed (lw_send() then refuses the uplink).
 */
LW_Status_t lw_fcnt_reserve(void);

/**
 * @brief Sets the FCnt reserve for a new next uplink counter (AT+LW=ULDL), also lower than before.
 *
 * @param next Next uplink counter.
 * @return LW_OK or LW_ERROR (EEPROM write failed).
 */
LW_Status_t lw_fcnt_reserve_reset(uint32_t next);

/**
 * @brief Continues the uplink counter from the FCnt reserve after a restore.
 *
 * Call right after every LmHandlerConfigure() (boot, TEST -> LWABP). The restored context may hold an
 * older counter (last store, RAM copy): when next counter < S, sets FCntUp = S - 1 (next uplink uses S).
 * The ABP activation does not reset FCnt.
 */
void lw_fcnt_boot(void);

/**
 * @brief Received frame, to be called from OnRxData (lora_app.c) for every RX event.
 *
 * Passes the frame to the #LW_RxCb_t callback.
 *
 * @param appData Application data (buffer valid only during the call).
 * @param params  RX parameters.
 */
void lw_rx_done(LmHandlerAppData_t *appData, LmHandlerRxParams_t *params);

/**
 * @brief Registers the callback for the end of an lw_send() uplink.
 *
 * @param cb Callback, NULL = none.
 */
void lw_set_tx_done_callback(LW_TxDoneCb_t cb);

/**
 * @brief Registers the callback for received frames.
 *
 * @param cb Callback, NULL = none.
 */
void lw_set_rx_callback(LW_RxCb_t cb);

#endif /* LORAWAN_APP_LW_LINK_H_ */

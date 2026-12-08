/**
 * @file    lw_config.h
 * @author  pesek
 * @date    30. 10. 2026
 * @brief   LoRaWAN parameters set in the stack (region, DR, channels, class, ADR, power, duty cycle,
 *          network type, RX delays, frame counters).
 *
 * EEPROM setters (DR, DC, NET) write the EEPROM; DR, DC and NET are applied again at every boot by
 * lw_boot_apply(). NVM setters (channels, class, ADR, power, RX delays, frame counters) change the
 * LoRaWAN NVM context and store it right away (lw_nvm_changed() -> lw_nvm_store(), about 45 ms when
 * something changed). A failed store makes the setter return its error (#LW_ERROR, or #LW_BUSY_ERROR
 * when LoRaMac is busy); the value stays applied in RAM and is written by the next store.
 * In TEST mode every NVM setter applies the value in RAM and returns #LW_ERROR (no store in TEST); the
 * change is lost when leaving TEST: LoRaWAN_Reconfigure() restores the context saved at TEST entry.
 * Also an unchanged value calls the store: it writes a change left by a failed store (nothing is
 * written when nothing changed).
 * Setters that touch LoRaMac state return #LW_BUSY_ERROR while LoRaMac is busy (TX / RX windows).
 */

#ifndef LORAWAN_APP_LW_CONFIG_H_
#define LORAWAN_APP_LW_CONFIG_H_

#include "lw_types.h"

/**
 * @name Sub-GHz radio frequency range
 * STM32WL sub-GHz radio: 150..960 MHz (RM0461). Radio.CheckRfFrequency() always returns true
 * (radio.c), so the range is checked by lw_rf_freq_valid().
 * @{
 */
#define LW_RF_FREQ_MIN_HZ   150000000UL     /**< Lowest radio frequency [Hz]. */
#define LW_RF_FREQ_MAX_HZ   960000000UL     /**< Highest radio frequency [Hz]. */
/** @} */

/**
 * @brief Checks that a frequency is inside the radio range.
 *
 * @param freq Frequency [Hz].
 * @return true when #LW_RF_FREQ_MIN_HZ <= @p freq <= #LW_RF_FREQ_MAX_HZ.
 */
bool lw_rf_freq_valid(uint32_t freq);

/**
 * @brief Sets the active LoRaWAN region.
 *
 * Only EU868 is supported (single region build). Refused while a session is active
 * (LmHandlerSetActiveRegion() refuses it): deactivate first with lw_abp_deactivate().
 *
 * @param regionSet Region, only LORAMAC_REGION_EU868.
 * @retval LW_OK    Region set (or already active).
 * @retval LW_ERROR Region not supported, session active, or the stack refused it.
 */
LW_Status_t lw_region_set(LoRaMacRegion_t regionSet);

/**
 * @brief Sets the uplink data rate (AT+DR).
 *
 * With ADR on, ADR is switched off for the call only (LmHandlerSetTxDatarate() refuses the DR
 * while ADR is on), so the server may change the DR again by LinkADRReq; the DR is then a starting value.
 * The DR is stored in EEPROM (source of truth, applied at every boot by lw_boot_apply()).
 *
 * @param dr Data rate, EU868: 0..7 (DR0 = SF12/125 kHz ... DR5 = SF7/125 kHz, DR6 = SF7/250 kHz, DR7 = FSK).
 * @retval LW_OK    Success.
 * @retval LW_ERROR DR refused by the stack, or the EEPROM write failed.
 */
LW_Status_t lw_dr_set(uint8_t dr);

/**
 * @brief Sets and enables a channel (AT+CH).
 *
 * The channel is written directly into the NVM context, so the default channels 0..2
 * (refused by LoRaMacChannelAdd()) can be changed too. The RX1 frequency is kept.
 * The duty cycle band is selected from the frequency (EU868 sub-bands, same table as
 * VerifyRfFreq() in RegionEU868.c). A frequency out of the EU868 sub-bands is allowed only
 * with CT OFF (lw_ct_set(false), Seeed customised band plans) and inside the radio range;
 * its duty cycle is accounted as band 0 (1 %).
 *
 * @param id     Channel index 0..15.
 * @param dr_min Lowest DR of the channel.
 * @param dr_max Highest DR of the channel.
 * @param freq   Frequency [Hz].
 * @retval LW_OK          Set (or the same values already set) and stored.
 * @retval LW_PARAM_ERROR Invalid index or frequency.
 * @retval LW_ERROR       NVM context not available, or the store failed.
 * @retval LW_BUSY_ERROR  LoRaMac busy.
 */
LW_Status_t lw_ch_set(uint32_t id, uint32_t dr_min, uint32_t dr_max, uint32_t freq);

/**
 * @brief Disables a channel: clears its mask bit and its parameters in the NVM context.
 *
 * Like lw_ch_set(), it also works for the default channels 0..2. Keep at least one channel
 * enabled, the stack cannot send without one.
 *
 * @param id Channel index 0..15.
 * @retval LW_OK          Disabled (or already disabled) and stored.
 * @retval LW_PARAM_ERROR Invalid index.
 * @retval LW_ERROR       NVM context not available, or the store failed.
 * @retval LW_BUSY_ERROR  LoRaMac busy.
 */
LW_Status_t lw_ch_disable(uint32_t id);

/**
 * @brief Sets the device class (AT+CLASS).
 *
 * @param class CLASS_A, CLASS_B or CLASS_C. Class B / C need an active session.
 * @retval LW_OK         Set and stored.
 * @retval LW_ERROR      Refused by LmHandlerRequestClass(), or the store failed.
 * @retval LW_BUSY_ERROR Store not possible, LoRaMac busy.
 */
LW_Status_t lw_class_set(DeviceClass_t class);

/**
 * @brief Enables / disables ADR (AT+ADR).
 *
 * Never changes the DR in EEPROM. OFF -> ON resets the TX power to index 0 with the region antenna
 * gain: the network sets the power by LinkADRReq as an index, a FORCE power (lw_power_set()) would
 * shift it. ADR ON when already on changes nothing.
 *
 * @param adr true = ADR on.
 * @retval LW_OK         Set and stored.
 * @retval LW_ERROR      Refused by the stack, or the store failed.
 * @retval LW_BUSY_ERROR LoRaMac busy.
 */
LW_Status_t lw_adr_set(bool adr);

/**
 * @brief Sets the TX power (AT+POWER).
 *
 * - @p force = false: @p dbm must be a value of the region table, EU868: MaxEirp (16 dBm) - 2 * n,
 *   n = 0..7 (16, 14, ... 2 dBm). The power index is n, the antenna gain is the region default.
 * - @p force = true: any value -9..22 dBm (HP PA range). Index 0 is used and the antenna gain
 *   is set to MaxEirp - @p dbm, so the radio output is exactly @p dbm. Not limited by the region.
 *
 * The index and the antenna gain are written as current and default values (they survive the
 * reset of the MAC parameters). Also allowed with ADR on: the value is then a starting value.
 *
 * @param dbm   Output power [dBm].
 * @param force true = any value of the HP PA range, false = region table value.
 * @retval LW_OK          Set (or the same value already set) and stored.
 * @retval LW_PARAM_ERROR Not a region table value, or refused by LmHandlerSetTxPower().
 * @retval LW_ERROR       NVM context not available, @p force and @p dbm out of -9..22, or the store failed.
 * @retval LW_BUSY_ERROR  LoRaMac busy.
 */
LW_Status_t lw_power_set(long dbm, bool force);

/**
 * @brief Enables / disables the duty cycle limitation (AT+LW=DC).
 *
 * Stored in EEPROM. LmHandlerConfigure() sets the region default (ON) at every start, lw_boot_apply()
 * applies the EEPROM value again.
 *
 * @param enable true = duty cycle limitation on.
 * @retval LW_OK    Success.
 * @retval LW_ERROR EEPROM write failed.
 */
LW_Status_t lw_dc_set(bool enable);

/**
 * @brief Sets the network type (AT+LW=NET): public / private sync word.
 *
 * Stored in EEPROM. LmHandlerConfigure() sets LORAWAN_PUBLIC_NETWORK at every start, lw_boot_apply()
 * applies the EEPROM value again.
 *
 * @param public 1 = public network, any other value = private network.
 * @retval LW_OK    Success.
 * @retval LW_ERROR EEPROM write failed.
 */
LW_Status_t lw_net_set(uint8_t public);

/**
 * @brief Sets the RX1 window delay (AT+DELAY=RX1).
 *
 * @param delay Delay after the end of the uplink [ms]. Keep it smaller than the RX2 delay.
 * @retval LW_OK         Set and stored.
 * @retval LW_ERROR      Refused by the stack, or the store failed.
 * @retval LW_BUSY_ERROR Store not possible, LoRaMac busy.
 */
LW_Status_t lw_rx1Delay_set(uint32_t delay);

/**
 * @brief Sets the RX2 window delay (AT+DELAY=RX2).
 *
 * @param delay Delay after the end of the uplink [ms].
 * @retval LW_OK         Set and stored.
 * @retval LW_ERROR      Refused by the stack, or the store failed.
 * @retval LW_BUSY_ERROR Store not possible, LoRaMac busy.
 */
LW_Status_t lw_rx2Delay_set(uint32_t delay);

/**
 * @brief Sets the uplink frame counter (AT+LW=ULDL).
 *
 * The stack keeps the LAST uplink counter, so FCntUp = @p ul - 1 is written.
 * @p ul = 0 is changed to 1: LoRaMacCryptoSecureMessage() refuses a counter smaller than FCntUp
 * (0xFFFFFFFF would block every uplink).
 *
 * @param ul Frame counter of the next uplink.
 * @retval LW_OK         Set (or the same value already set) and stored.
 * @retval LW_ERROR      NVM context not available, or the store failed.
 * @retval LW_BUSY_ERROR LoRaMac busy.
 */
LW_Status_t lw_ul_set(uint32_t ul);

/**
 * @brief Sets the downlink frame counter (AT+LW=ULDL).
 *
 * @param dl Frame counter of the last received downlink. 0 = no downlink yet
 *           (FCNT_DOWN_INITIAL_VALUE), otherwise a downlink with FCnt 0 would be refused as a duplicate.
 * @retval LW_OK         Set (or the same value already set) and stored.
 * @retval LW_ERROR      NVM context not available, or the store failed.
 * @retval LW_BUSY_ERROR LoRaMac busy.
 */
LW_Status_t lw_dl_set(uint32_t dl);

/**
 * @brief Applies DR, DC and NET from @c eeprom_vars to the stack (stack only, writes no EEPROM).
 *
 * LmHandlerConfigure() overwrites them with the defaults: called first at every boot (auto_init_run(),
 * before any activation, so the ABP activation takes the EEPROM DR as the default DR) and by
 * LoRaWAN_Reconfigure() (TEST -> LWABP). ADR is switched off around the DR (LmHandlerSetTxDatarate()
 * refuses it with ADR on).
 *
 * @retval LW_OK    Applied.
 * @retval LW_ERROR NET or DR refused by the stack (the other values are applied).
 */
LW_Status_t lw_boot_apply(void);

#endif /* LORAWAN_APP_LW_CONFIG_H_ */

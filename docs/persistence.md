# Persistence

| Store | Where | Holds | Written by | Read at boot |
|---|---|---|---|---|
| EEPROM emulation | Flash from `0x0803A000` (ST `EEPROM_Emul`, `NB_OF_VARIABLES` = 132, [eeprom_emul_conf.h](../STM32CubeIDE/Core/Inc/eeprom_emul_conf.h)) | `eeprom_vars`, `init_phase`, profile ID, AT+EEPROM user area | `eeprom_set_*()` immediately, `eeprom_profile_write()` (`AT+PROFILE`), `eeprom_set_init_phase()` (profile apply); nothing else at boot | `eeprom_init()` (EE_Init), then `eeprom_vars_init()` (read only) |
| LoRaWAN NVM context | Two flash pages `0x0803F000` (`LW_NVM_PAGE_A`) and `0x0803F800` (`LW_NVM_PAGE_B`); the current one is EEPROM VA 114 | `LoRaMacNvmData_t`: keys, DevAddr, activation, FCnt, channels, DR, power, RX delays, class, ADR, NbTrans, ... | `lw_nvm_store()` (every NVM setter, key / DevAddr commands, reset, profile apply, `lw_nvm_check()` after an uplink) | `LmHandlerConfigure()` (RAM copy first, then the current page); `lw_nvm_page_init()` before it; `lw_fcnt_boot()` after it |
| Flash (const) | `profiles[]` ([init_config.c](../STM32CubeIDE/Modem/config/init_config.c)) | Configuration profiles | firmware build | `eeprom_vars_init()` (EE part), `profile_apply()` (NVM part) |
| RAM | `eeprom_vars`, `dev_state` | Live copy of the settings, device state | – | filled at every boot |

Code: [eeprom_wrapper.h](../STM32CubeIDE/Modem/config/eeprom_wrapper.h) / [eeprom_wrapper.c](../STM32CubeIDE/Modem/config/eeprom_wrapper.c),
[lw_core.c](../STM32CubeIDE/Modem/lw/lw_core.c) → `lw_nvm_store()`.

## EEPROM variables

Reads use `EE_ReadVariable32bits()` directly; writes go through `ee_write()` ([eeprom_wrapper.c](../STM32CubeIDE/Modem/config/eeprom_wrapper.c)).
`eeprom_init()` (boot, from `main()`, before `eeprom_vars_init()`) is the only EEPROM failure handling: `EE_Init(EE_FORCED_ERASE)`; when it fails,
`EE_Format(EE_FORCED_ERASE)` and `EE_Init()` again. It returns `EE_Status` (`EE_OK` or the last error); the caller ignores it, nothing is reported on the
AT UART and the modem never stops. There are no availability guards.
- After a successful erase and retry all settings are lost (modem not configured, `AT+PROFILE` needed). The NVM flash pages are untouched, but the page
  index (VA 114) and the FCnt reserve (VA 113) are lost: page A is restored (possibly the older one) and the uplink counter can go back
  ([known-issues.md](known-issues.md)).
- If the retry fails too, the code reads and writes the EEPROM emulation as usual and the results are undefined: reads may fail or give `EE_NO_DATA`
  (the defaults of the default profile stay), writes fail.

Compile-time checks: `EE_VA_NVM_PAGE <= NB_OF_VARIABLES` and `EE_VA_USER_MAX < EE_VA_FCNT_RESERVE` (eeprom_wrapper.c);
`sizeof(LoRaMacNvmData_t) <= LW_NVM_PAGE_SIZE` (2048 B, one flash page; lw_core.c, see NVM context below).

| VA | Variable | Default | AT command |
|---|---|---|---|
| 1 | `init_phase` (`EE_VA_INIT_PHASE`) | 0 not configured, 1 `AT+PROFILE` stored (not applied yet), 2 applied | – (see [boot.md](boot.md)) |
| 2 | `uart_baud` | 9600 | AT+UART=BR |
| 3 | `uart_timeout_ms` | 1000 | AT+UART=TIMEOUT |
| 4 | `dr` | 2 | AT+DR |
| 5 | `dc` | 0 (OFF) | AT+LW=DC |
| 6 | `net` | 0 (private) | AT+LW=NET |
| 7 | reserved (was LDRO; `AT+LW=LDRO` is echo only, the slot is not reused) | | – |
| 8 | `thld_dbm` | −65 | AT+LW=THLD |
| 9 | `dumrx` | 1 (ON) | AT+LW=DUMRX |
| 10 | `port` | 8 | AT+PORT |
| 11 | `retry` | 1 | AT+RETRY |
| 12 | `wdt` | 1 (IWDG on) | AT+WDT |
| 13 | `ct` | 0 (Seeed relaxations) | AT+LW=CT |
| 14 | `lowpower_auto` (`EE_VA_LOWPOWER`) | 1 (AUTOON) | AT+LOWPOWER=AUTOON\|AUTOOFF |
| 15 | profile ID the modem is configured with (`EE_VA_PROFILE_ID`) | none (`PROFILE_NONE`; the default profile is used in RAM) | – (see [boot.md](boot.md)) |
| 16 | reserved (hash of the applied profile, not implemented) | | – |
| 17–112 | user area, 96 × 4 B | | AT+EEPROM |
| 113 | FCnt reserve S (`EE_VA_FCNT_RESERVE`): no uplink has used a counter >= S; none = no reserve | none | `AT+LW=ULDL` (sets it), otherwise automatic (see "FCnt reserve") |
| 114 | current NVM page (`EE_VA_NVM_PAGE`): 0 = A, 1 = B | none = A | automatic (`lw_nvm_write()`) |

- `ee_write()` writes only when the value changed. A write may trigger `EE_CleanUp()`, which erases
  flash pages and stalls the CPU: not during a LoRaWAN TX / RX window.
- `eeprom_profile_write(id)` (from `AT+PROFILE`) writes in this order: `init_phase = INIT_PHASE_NONE`; DR, DC, NET, THLD, DUMRX, PORT,
  RETRY, CT, LOWPOWER; UART_BR, UART_TIMEOUT, WDT (active only after a reset, so just before the ID); PROFILE_ID;
  `init_phase = INIT_PHASE_FIRST` last, only if all writes succeeded. On a failure it reloads `eeprom_vars` with `eeprom_vars_init()`
  and returns `EE_WRITE_ERROR`; `eeprom_vars` is set to the profile only after everything was written.
- `eeprom_vars_init()` only reads: without a valid profile ID `eeprom_vars` is the default profile's EE part in RAM and the
  phase is NONE; an unknown `init_phase` value is taken as NONE; stored EE variables (e.g. set by AT before `AT+PROFILE`) overlay it.
- DR, DC and NET are **EEPROM-only** settings (`lw_dr_set()`, `lw_dc_set()`, `lw_net_set()`): they change the stack at once and
  make no NVM store; the EEPROM is the source of truth. `lw_boot_apply()` copies them from `eeprom_vars` into the stack at every boot
  and after TEST → LWABP.
- The defaults in the table are those of `PROFILE_DEFAULT`; the EEPROM holds the live values
  (`eeprom_vars`), changed by the AT commands. UART baud, WDT and low power are part of the profile so the
  host knows their values; baud and WDT take effect after a reset.

## NVM context

- Stored by `lw_nvm_store()` (no argument) → `LmHandlerNvmDataStore()` → `OnStoreContextRequest()` (lora_app.c) → `lw_nvm_write()`
  ([lw_core.c](../STM32CubeIDE/Modem/lw/lw_core.c)). The stack decides from its group CRCs: an unchanged context is not written (OK).
  Right after `LmHandlerNvmDataStore()` (every path) `lw_nvm_store()` calls `lw_mac_resume()` (Class B beaconing, Class C reception), see [stack-constraints.md](stack-constraints.md).
  Refused in TEST mode (`LW_ERROR`) and while LoRaMac is busy an `lw_send()` uplink runs or a Class B window is open (`LW_BUSY_ERROR`)
  ([stack-constraints.md](stack-constraints.md)). A failed store flags all groups again, so the next one writes everything.
  There is no automatic retry.
- **Two pages.** `lw_nvm_write()` writes the page that is not current (`FLASH_IF_Write()` erases, programs and verifies it), then
  switches EE_VA_NVM_PAGE to it (`ee_write()`). A power cut during the page write leaves the current page complete; a power cut
  before the switch keeps the old page. If the switch fails, `lw_nvm_page_init()` re-reads the index from EEPROM (`ee_write()` can fail after
  the value was written) and the store counts as failed. The restore callback `lw_nvm_read()` reads the current page.
  `lw_nvm_page_init()` loads the index in `LoRaWAN_Init()` before `LmHandlerConfigure()`; it is needed also when the context comes from
  the RAM copy (a later store uses the index). A missing variable (never switched, EEPROM lost) = page A.
  `lw_nvm_stored()` = pointer to the current page (read by `lw_nvm_check()`).
- **Size check.** `LW_NVM_PAGE_SIZE` (2048 B, [lw_core.h](../STM32CubeIDE/Modem/lw/lw_core.h)) is one flash page; `_Static_assert` in lw_core.c breaks
  the build if `sizeof(LoRaMacNvmData_t)` outgrows it (a store to page A would overwrite page B). The size is 1468 B (0x5BC, from the map / `nm`), 580 B spare.
  It changes only with the build (LoRaWAN or region version, middleware update); Class B is already enabled and the channel array is already 96.
- A store is slow and stalls the CPU (flash erase); the FCnt reserve write (`ee_write()`, may run `EE_CleanUp()`) happens before an uplink and
  in `OnTxData()` after it, when the radio is idle.
- **Network changes.** `lw_nvm_check()` (end of an uplink, see below) compares `MacGroup2.Crc32`, `RegionGroup2.Crc32` and
  `MacGroup1.ChannelsTxPower` of the live context with the current page and calls `lw_nvm_store()` when they differ: DR, ADR
  state, NbTrans, RX delays, channels and power changed by the network (MAC commands) reach flash after the uplink. Skipped in TEST,
  while LoRaMac is busy or an `lw_send()` uplink is in progress (the end of that uplink checks again). The other groups (FCnt, runtime state)
  change at every uplink and do not trigger a store.
- **NVM setters store right away** (`lw_nvm_changed()` → `lw_nvm_store()`): channels, class, ADR, power, UL / DL counters, RX1 / RX2 delay, rept;
  also for an unchanged value (writes a change left by a failed store; nothing is written if nothing changed). `lw_nvm_defer(true)`
  suspends it: the profile apply and `AT+LW=ULDL` set several values and store once. In TEST mode the setters apply the value
  in RAM and return `LW_ERROR`; the change is lost when leaving TEST (`LoRaWAN_Reconfigure()` restores the context saved at TEST entry).
- `AT+KEY` / `AT+ID` (MIB path) call `lw_nvm_store()` after a successful set; errors are mapped (`AT_BUSY_ERROR`, `AT_ERROR`).
  A store while not activated saves the activation as NONE.
- `lw_nvm_store_all()` (flags all groups, then stores): the profile apply (`profile_apply()`) and the boot after a restore from the RAM copy.
- Entering TEST (`lw_mode_set(1)`) stores first, then `LmHandlerHalt()` copies the context to the stack's RAM copy;
  `LoRaWAN_Reconfigure()` restores it when leaving TEST.
- **Reset** (`dev_reset()`: `AT+RESET`, a changing `AT+WDT`, `AT+PROFILE`) calls `lw_nvm_save_for_reset()`:
  - store OK: the RAM copy is zeroed, the next boot restores from flash like after a power cycle;
  - LWABP and store refused / failed: `lw_tx_abort()` (restores `NbTrans` after a confirmed uplink) and `LmHandlerHalt()` copy the
    current context into the RAM copy; the next boot restores from it (`lw_ctx_from_ram()`) and `auto_init_run()` stores it to flash;
  - TEST: the RAM copy from TEST entry is kept (same boot path).
  A watchdog reset also leaves the RAM copy, so it takes the same path.
- Overwritten after every restore: DC and NET (`LmHandlerConfigure()` defaults) and DR; all three are set again by `lw_boot_apply()`
  from EEPROM.

## End of an uplink

`OnTxData()` ([lora_app.c](../STM32CubeIDE/LoRaWAN/App/lora_app.c)) acts on an MCPS confirm only: `lw_fcnt_reserve()`, `lw_tx_done()`, then it
posts the sequencer task `CFG_SEQ_Task_LoRaStoreContextEvent` = `lw_tx_finish()` ([lw_link.c](../STM32CubeIDE/Modem/lw/lw_link.c)). The task runs after
`LoRaMacProcess()` has handled the downlink and updated the group CRCs ([stack-constraints.md](stack-constraints.md)): `lw_tx_finish()` runs
`lw_nvm_check()` and then the TX-done callback (`AT_msghex_result()`: `Done`). `Done` therefore means sent and saved; downlink lines come before it
([at-commands.md](at-commands.md)). Details in [architecture.md](architecture.md).

## FCnt reserve

The uplink counter (`FCntUp` in the NVM context) is not stored after every uplink. EEPROM VA 113 holds S: no uplink has ever used
a counter >= S ([lw_link.c](../STM32CubeIDE/Modem/lw/lw_link.c)).

- `lw_fcnt_reserve()`: next = `FCntUp + 1`; when next + 1 >= S (or no S yet) writes S = next + 6 (`LW_FCNT_RESERVE`), i.e. one EEPROM write per
  5 uplinks. Called in `lw_send()` before the confirmed-uplink NbTrans swap (a write failure gives `LW_ERROR` / `AT_ERROR`, nothing is sent) and
  in `OnTxData()` for every MCPS confirm, also for uplinks the stack sends itself (e.g. an empty frame after a confirmed downlink).
- `lw_fcnt_boot()`: called right after every `LmHandlerConfigure()` (`LoRaWAN_Init()`, `LoRaWAN_Reconfigure()`). When the restored
  `FCntUp + 1` is lower than S, sets `FCntUp = S - 1`. After every boot (power cut, `AT+RESET`, TEST → LWABP) the counter therefore
  skips up to 6 values; none is used twice, so a network server that checks the frame counter accepts the uplinks.
- `AT+LW=ULDL` (`lw_ul_set()`) sets `FCntUp` and resets S with `lw_fcnt_reserve_reset()` (S = next + 6), also downwards (counter reset on the
  network server).
- Downlink counters and the other context groups reach flash only with a store made for another reason (`lw_nvm_check()` ignores them).

## Profiles and live data ([init_config.h](../STM32CubeIDE/Modem/config/init_config.h))

- `profiles[PROFILE_COUNT]` (`const`, flash): configuration profiles, currently three (`PROFILE_DEFAULT`, `PROFILE_EU868`, `PROFILE_DEFAULT_CLASS_B`).
  A profile has an **EE part** (`EepromVars_t`: UART baud and timeout, DR, DC, NET, THLD, DUMRX, port,
  retry, WDT, CT, low power) and an **NVM part** (`NvmVars_t`: 16 channels, ADR, class, power, RX1 / RX2
  delay, rept). The default profile: 8 channels 863.8-865.2 MHz DR0-5 (8..15 disabled), ADR off, class A,
  power 18, RX delays 1000 / 10000 ms, rept 1; EE defaults as in the table above.
  `PROFILE_DEFAULT_CLASS_B`: the same as the default profile, except class B and RX2 delay 2000 ms. Accepted by `profile_check()`
  only with Class B compiled in (`LORAMAC_CLASSB_ENABLED`, [lorawan_conf.h](../STM32CubeIDE/LoRaWAN/Target/lorawan_conf.h), now 1).
  `PROFILE_EU868`: 8 channels 868.1, 868.3, 868.5, 867.1, 867.3, 867.5, 867.7, 867.9 MHz DR0-5 (8..15 disabled),
  ADR on, class A, power 14 (applied FORCE = conducted dBm; the code comment: 14 dBm + 2.15 dBi = 16 dBm EIRP, the EU868
  maximum), RX delays 1000 / 2000 ms, rept 1. EE part: UART 9600 / 1000 ms, DR 0, DC ON, NET public, THLD 0 (LBT off), DUMRX OFF, port 8, retry 1, WDT on, CT 1 (strict LoRaWAN), low power AUTOON.
  Differs from the default profile in: DR, DC, NET, THLD, DUMRX, CT, ADR, power, RX2 delay, channel set.
- `eeprom_vars` (RAM, `EepromVars_t`): `eeprom_vars_init()` starts it as a copy of the EE part of the stored profile (RAM only, not written to EEPROM); it holds the
  current settings (the code reads them from here; the `eeprom_set_*()` setters update it and EEPROM). The NVM part of a
  profile has no RAM copy: `profile_apply()` reads `profiles[id].nvm` directly and after the apply the NVM context is the
  source of truth (network MAC commands change these values).
- Device identity (AppSKey, NwkSKey, DevAddr) is not in the firmware and not in a profile: it lives in the NVM
  context, set by `AT+KEY` / `AT+ID`. Switching profiles keeps it.
- `dev_state` (RAM): `init_phase` and `profile_id` (copies of the EEPROM values) and `lowpower_once`
  (`AT+LOWPOWER`, RAM only, lost at reset).
- The working mode is not stored: it is derived from the stack (`lw_mode_get()`,
  [stack-constraints.md](stack-constraints.md)).
- A profile changed by a firmware update is not detected on a configured module (no hash yet,
  [known-issues.md](known-issues.md)).

# Boot sequence

The path through the boot is decided by `init_phase` (`EE_VA_INIT_PHASE`, VA 1) in EEPROM
([eeprom_wrapper.h](../STM32CubeIDE/Modem/config/eeprom_wrapper.h)). The profile the modem is configured with is
stored as profile ID (`EE_VA_PROFILE_ID`, VA 15). Both are copied to `dev_state`
([init_config.h](../STM32CubeIDE/Modem/config/init_config.h)) by `eeprom_vars_init()`.

| `init_phase` | Meaning |
|---|---|
| 0 `INIT_PHASE_NONE` | Not configured: no data, no valid profile ID, or `AT+PROFILE` interrupted |
| 1 `INIT_PHASE_FIRST` | `AT+PROFILE` stored the profile's EEPROM part; the profile is applied at the next boot (or the apply failed and is retried) |
| 2 `INIT_PHASE_DONE` | Configured with the stored profile |

The profile ID is valid only if it is below `PROFILE_COUNT`, otherwise `PROFILE_NONE` (0xFF); without a valid ID
the phase is `INIT_PHASE_NONE` whatever is stored at VA 1. Profiles: [persistence.md](persistence.md).
At boot EEPROM is written only by the profile apply (`init_phase` = DONE); otherwise only `AT+PROFILE` (`eeprom_profile_write()`) and the AT setters write it.

## Steps

| # | Step | Where |
|---|---|---|
| 1 | HAL, system clock | [main.c](../STM32CubeIDE/Core/Src/main.c) → `main()` |
| 2 | EEPROM emulation init `eeprom_init()`: `EE_Init(EE_FORCED_ERASE)`; on failure `EE_Format(EE_FORCED_ERASE)` and `EE_Init()` again (all settings lost, the modem is not configured). The returned `EE_Status` is ignored: it never stops the boot and nothing is printed. If the retry fails too, the EEPROM is used as usual with undefined results (reads fail or give no data and the default profile values stay; writes fail, so no profile apply, no NVM store and no uplink, see [known-issues.md](known-issues.md)). Then `eeprom_vars_init()` (read only): profile ID (valid if below `PROFILE_COUNT`), `init_phase` (only with a valid ID), `eeprom_vars` = the EE part of the stored profile (`PROFILE_DEFAULT` if none; RAM only), then the stored EE variables overlay it, also when not configured (a missing variable keeps the profile value) | `main()` (USER CODE SysInit) → `eeprom_init()`, [eeprom_wrapper.c](../STM32CubeIDE/Modem/config/eeprom_wrapper.c) → `eeprom_vars_init()` |
| 3 | GPIO, then UTIL_TIMER + RTC, debug pins, trace / UART (baud from `eeprom_vars`), measurements, low power manager; trace level OFF | `MX_GPIO_Init()`, [app_lorawan.c](../STM32CubeIDE/LoRaWAN/App/app_lorawan.c) → `MX_LoRaWAN_Init()` → `SystemApp_Init()` ([sys_app.c](../STM32CubeIDE/Core/Src/sys_app.c)) |
| 4 | LoRaWAN stack init: `FLASH_IF_Init()`, `lw_nvm_page_init()` (current NVM page from EEPROM VA 114), sequencer tasks, `LmHandlerInit()`, `LmHandlerConfigure()` (NVM context restore: the stack's RAM copy first, the current flash page otherwise; DC / NET / DR defaults), `lw_fcnt_boot()` (uplink counter continues from the FCnt reserve, see [persistence.md](persistence.md)), the end-of-uplink task `lw_tx_finish()`, AT callbacks, `LoRaMacStart()` if the MAC is still stopped (LWABP = MAC running) | [lora_app.c](../STM32CubeIDE/LoRaWAN/App/lora_app.c) → `LoRaWAN_Init()` |
| 5 | `dev_log_set(VLEVEL_H)` if `DEBUGGING == 1` (`sys_conf.h`), so the `DEBUG_PRINTF` lines are visible | `main()` (USER CODE 2) |
| 6 | IWDG, if `eeprom_vars.wdt == 1` | `main()` → `MX_IWDG_Init()` |
| 7 | Boot autoconfiguration, see below | [auto_init.c](../STM32CubeIDE/Modem/config/auto_init.c) → `auto_init_run()` |
| 8 | Main loop: `MX_LoRaWAN_Process()` → `UTIL_SEQ_Run()` | `main()` |

## Step 7: `auto_init_run()`

The device identity (AppSKey, NwkSKey, DevAddr) is not set at boot and the region is the compile-time
`ACTIVE_REGION` (EU868, [lora_app.h](../STM32CubeIDE/LoRaWAN/App/lora_app.h)). Keys and DevAddr come from the NVM
context restored in step 4. After every boot the next uplink counter is at least the FCnt reserve S, so it skips up to 6 values (not only after a power cut).

1. **`lw_boot_apply()`** (always, first): DR, DC, NET from `eeprom_vars` into the stack (`LmHandlerConfigure()` resets
   them); no EEPROM write. Before any activation, so that the ABP activation takes the EEPROM DR as its default DR.
2. **Profile apply** when `init_phase` is `INIT_PHASE_FIRST`, or `INIT_PHASE_DONE` with a context that is not activated
   (the last apply's store did not reach the flash). `profile_apply()`:
   - `profile_check()` (profile exists; a Class B profile needs Class B compiled in);
   - `lw_activate()`: ABP activation with the restored keys and DevAddr, waits for the join confirm (max 1 s);
   - the NVM part with the setters' stores deferred (`lw_nvm_defer()`): 16 channels (`lw_ch_set()`, or `lw_ch_disable()` for
     frequency 0), ADR, power (FORCE), RX1 / RX2 delay, rept, class last (a Class B request starts the beacon search);
   - `lw_nvm_store_all()` (one write of the whole context, the activation included), then `init_phase = INIT_PHASE_DONE` in EEPROM.
   The first failing step returns; `init_phase` is not changed, so the apply is repeated at the next boot.
   Then `profile_report()` prints `+PROFILE: <n>, DONE` or `+PROFILE: <n>, PENDING` (the host waits for it after `AT+PROFILE`).
   This is the only unsolicited line at a normal boot: a boot without an apply prints nothing (Seeed rule). The result of the EEPROM init is not reported.
3. **`INIT_PHASE_NONE`** (no profile): nothing is applied or activated, only a debug log; the modem waits for AT commands (`AT+PROFILE`).
   **`INIT_PHASE_DONE` and activated:** debug log only; the restored context is used as it is.
4. **Context from the RAM copy** (`lw_ctx_from_ram()`: watchdog reset, or `dev_reset()` could not store) and no successful apply:
   `lw_nvm_store_all()`, because flash may be older.
5. **`lw_mac_resume()`** (always, last): a restored Class C context is not receiving after `LmHandlerConfigure()` (`LoRaMacStart()` does not open RxC); reopens it. No-op for Class A / B without halted beaconing.

- Activation outside the boot: only `AT+MODE=LWABP` (`lw_mode_set(0)` → `lw_activate()`, no-op when activated), with or without a profile.
  `lw_send()` never activates: not activated → `LW_NOT_JOINED` ("Please join network first"). In the AT-only setup (`INIT_PHASE_NONE`)
  the host sends `AT+MODE=LWABP` before the first `AT+MSGHEX`. Activating before the boot apply is harmless: `profile_apply()` calls
  `lw_activate()` first. The lw layer does not read `dev_state` / `init_phase`.
- The EEPROM part of the profile has no apply step: `eeprom_profile_write()` stores it and the code reads
  `eeprom_vars`. CT is therefore already set when the channels are set (`lw_ch_set()` accepts out-of-band
  frequencies only with CT OFF). UART baud and WDT take effect after a reset.
- RX2 data rate and frequency are not part of a profile and cannot be set over AT (the commands were removed).

## Setting a profile: `profile_set()` / `AT+PROFILE`

`profile_set()` (auto_init.c) refuses: a profile that does not exist or (Class B profile) cannot be used by this build, a busy MAC or a running
`lw_send()` uplink, and a DevAddr that is 0 or equal to the chip-UID default (`GetDevAddr()` in sys_app.c, which `LmHandlerConfigure()`
fills in when none is set), i.e. not set by `AT+ID` (the keys are not checked). It is allowed in TEST mode (the reset leaves it). Then
`eeprom_profile_write()` ([persistence.md](persistence.md): order of the writes, `init_phase = FIRST` last; an interrupted write leaves the module not
configured). It applies nothing to the stack. `AT+PROFILE` answers `+PROFILE: <n>` and resets the module (`dev_reset()`); the next boot
applies the profile (UART baud and WDT need the reset). AT setters used before `AT+PROFILE` are overwritten by the profile.

**New module (host flow):** `AT+ID=DevAddr,...`, `AT+KEY=NWKSKEY,...`, `AT+KEY=APPSKEY,...` (each stores the NVM context at
once), then `AT+PROFILE=<n>`. The same `AT+PROFILE` switches the profile on a configured module.
The reset stores the context (`lw_nvm_save_for_reset()`, [persistence.md](persistence.md)); at the next boot the context was stored
not activated, so the apply runs the first activation (`lw_activate()`, class reset to class A) before the NVM part. Keys and DevAddr
are restored. On a configured module the restored context is activated and the profile is applied on top of it without a new join.

**Module from an older firmware:** `init_phase` 2 without a profile ID is phase NONE (not configured). Its
restored NVM context is activated and the stack restarts the MAC itself, so the module keeps working; the host
sends `AT+PROFILE` once.

A module with a lost NVM context and phase FIRST / DONE is activated by the apply with the stack's default keys
([known-issues.md](known-issues.md)).

## Paths

```mermaid
flowchart TD
  A["HAL, clock<br/>main()"] --> B["eeprom_init()<br/>eeprom_vars_init() (read only)"]
  B --> F["GPIO, timer, RTC, trace / UART, LPM<br/>MX_LoRaWAN_Init()"]
  F --> G["NVM page index, stack init + NVM context restore<br/>(RAM copy, else current page), FCnt reserve<br/>LoRaWAN_Init()"]
  G --> H["IWDG if wdt == 1"]
  H --> J["auto_init_run(): lw_boot_apply()<br/>DR, DC, NET from EEPROM"]
  J --> I{"init_phase"}
  I -- "FIRST, or DONE not activated" --> K["profile_apply(): lw_activate(), NVM part,<br/>lw_nvm_store_all(), phase DONE<br/>+PROFILE: n, DONE / PENDING"]
  I -- "NONE" --> N["No activation, wait for AT+PROFILE"]
  I -- "DONE, activated" --> D["Nothing (debug log)"]
  K --> R{"context from RAM copy<br/>and not applied?"}
  N --> R
  D --> R
  R -- yes --> S["lw_nvm_store_all()"]
  R -- no --> M["lw_mac_resume()"]
  S --> M
  M --> L["Main loop"]
```

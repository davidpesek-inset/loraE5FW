# Architecture

## Layers

```mermaid
flowchart TD
  Host["ESP32 host"] <-->|UART, AT commands / events| AT
  subgraph FW["LoRa-E5 firmware (STM32CubeIDE/)"]
    AT["AT layer: parsing + UART output<br/>lora_command.c, lora_at.c"]
    API["C API (callable without AT)<br/>lw_core, lw_config, lw_link, lw_options,<br/>dev_system, test_rf"]
    APP["LoRaWAN app glue<br/>lora_app.c"]
    PER["Persistence<br/>eeprom_wrapper (EEPROM emulation)"]
    MW["ST middleware<br/>LmHandler, LoRaMac 1.0.4, SubGHz_Phy"]
    AT --> API
    API --> MW
    API --> PER
    APP <--> MW
    APP --> API
  end
  MW <--> Radio["SubGHz radio"]
```

- **AT layer** only parses commands and prints responses. All functionality lives in the C API,
  so the same features can be used from C code (e.g. the boot configuration in `auto_init.c`).
- **C API** returns `LW_Status_t` ([lw_types.h](../STM32CubeIDE/Modem/lw/lw_types.h)); every
  public function is Doxygen-documented in its header.
- **Middleware** is the CubeWL `LoRaWAN_AT_Slave` stack, locally patched with weak hooks
  (see [stack-constraints.md](stack-constraints.md)).

## Modules

Source split: our own modules are in `STM32CubeIDE/Modem/` (`lw/` = LoRaWAN C API over the stack, `config/` = profiles, boot, EEPROM,
`device/` = `dev_system`, `debug/` = `demo_funcs`); `STM32CubeIDE/LoRaWAN/App/` holds only the (modified) ST `LoRaWAN_AT_Slave` example files
(`app_lorawan`, `lora_app`, `lora_at`, `lora_command`, `lora_info`, `test_rf`, headers). The whole project tree is a source folder in
`.cproject`; the `Modem/*` folders are on the include path.

| Module | Role |
|---|---|
| `lora_command.c` | AT command table, line reception, error printing |
| `lora_at.c` | AT handlers: parameter parsing, calls into the C API, response text, `AT_event_*` outputs |
| `lw_types.h` | `LW_Status_t`, `LW_TxResult_t`, TX/RX callback types |
| `lw_core` | NVM context: store (`lw_nvm_store()`, `lw_nvm_store_all()`, `lw_nvm_changed()` / `lw_nvm_defer()` for the setters), flash callbacks (`lw_nvm_write()` / `lw_nvm_read()`; two NVM pages A / B, `lw_nvm_page_init()`, `lw_nvm_stored()`), configuration check after an uplink (`lw_nvm_check()`), reset handling (`lw_nvm_save_for_reset()`); return to the class reception state after a halt / restart (`lw_mac_resume()`); ABP activation (`lw_activate()`, `lw_is_activated()`); mode LWABP/TEST (`lw_mode_set()`, `lw_mode_get()` = LoRaMac stopped); `lw_abp_deactivate()` |
| `lw_config` | Region, DR, channels (`lw_ch_set()`, `lw_ch_disable()`), class, ADR, power, DC, NET, RX delays, FCnt (no keys / DevAddr, see [known-issues.md](known-issues.md)). DR / DC / NET are EEPROM-only and re-applied by `lw_boot_apply()`; the others change the NVM context and store it at once ([persistence.md](persistence.md)) |
| `lw_link` | `lw_send()` (never activates: `LW_NOT_JOINED` when not activated), end of the uplink (`lw_tx_done()`, `lw_tx_finish()`) / RX callbacks, `lw_tx_abort()`, FCnt reserve (`lw_fcnt_reserve()`, `lw_fcnt_reserve_reset()`, `lw_fcnt_boot()`), port, retry (confirmed), rept (NbTrans) |
| `lw_options` | Seeed options CT / DUMRX / THLD + strong definitions of the middleware weak hooks |
| `dev_system` | Reset (`dev_reset()`: saves the NVM context first), WDT, log level, UART baud / timeout, low power (auto mode stored in EEPROM), RTC |
| `lora_app.c` | LmHandler init, configuration and callbacks (store / restore callbacks call `lw_nvm_write()` / `lw_nvm_read()`, join confirm calls `lw_join_confirm()`), `LoRaWAN_Reconfigure()` |
| `init_config` | Data only: configuration profiles (`profiles[]`, const), `eeprom_vars` (RAM copy of the EEPROM part), `dev_state` (`init_phase`, profile ID, `lowpower_once`). Types and constants in `init_config.h` ([persistence.md](persistence.md)) |
| `auto_init` | Boot decision and autoconfiguration: `auto_init_run()` called from `main()`: `lw_boot_apply()` (DR / DC / NET from EEPROM), then `profile_apply()` (activation + NVM part + store) when a profile is pending or the module is not activated; not configured → waits for AT commands. `profile_set()` (`AT+PROFILE`) stores a profile, `profile_report()` prints its state ([boot.md](boot.md)) |
| `eeprom_wrapper` | EEPROM emulation: `eeprom_init()` at boot (erase and retry, returns `EE_Status` that is ignored, never stops the modem, nothing reported), `ee_write()` (writes only a changed value; reads are `EE_ReadVariable32bits()` directly), `eeprom_vars_init()` fills `eeprom_vars` and `dev_state`, `eeprom_set_*()` setters update `eeprom_vars` and EEPROM, `eeprom_profile_write()` stores a profile's EE part ([persistence.md](persistence.md)) |
| `demo_funcs` | Demo and debug helpers, not part of the boot; no other file includes `demo_funcs.h` (unused): `print_config()` prints the active configuration (reads NVM context, secure element, EEPROM / RAM variables; keys in clear) |
| `test_rf` | AT+TEST mode: RF test functions using the radio directly |

CubeMX is no longer used (decision 2026-12-08): generated code in `STM32CubeIDE/Core/` (`main.c`, `sys_app.c`, `sys_conf.h`, `usart.c`, ...)
and the ST example code may be edited. Our additions are kept apart where practical (inside `USER CODE BEGIN/END` blocks or in our own files).

## Data flow

- **Uplink:** `lw_send()` ([lw_link.c](../STM32CubeIDE/Modem/lw/lw_link.c)) → `lw_fcnt_reserve()` → `LmHandlerSend()` →
  TX done → `OnTxData()` ([lora_app.c](../STM32CubeIDE/LoRaWAN/App/lora_app.c)), MCPS confirm only: `lw_fcnt_reserve()`, `lw_tx_done()`
  (restores NbTrans, keeps the result), posts the task `CFG_SEQ_Task_LoRaStoreContextEvent` → `lw_tx_finish()`: ends the busy state,
  `lw_nvm_check()` (stores changed network configuration), then the registered TX-done callback (`AT_msghex_result()` for the AT layer: `Done`).
  `lw_send()` is busy until `lw_tx_finish()`. See [persistence.md](persistence.md), [stack-constraints.md](stack-constraints.md).
- **Downlink:** `OnRxData()` → `lw_rx_done()` → registered RX callback (`AT_event_receive()`). It runs before `lw_tx_finish()`, so the `+EVT` lines come before `Done`.
- **AT command:** UART RX → `CMD_Process()` task → command table → handler in `lora_at.c` (`AT_lw_error()` maps `LW_*` to AT errors).
- **Configuration change:** AT handler → `lw_*` setter → stack, then `lw_nvm_changed()` → `lw_nvm_store()` → `LmHandlerNvmDataStore()` → `lw_nvm_write()` (flash page). EEPROM settings (DR, DC, NET, port, ...) → `eeprom_set_*()`.

## Execution model

- Bare metal, cooperative: `main()` loops on `MX_LoRaWAN_Process()` → `UTIL_SEQ_Run()`.
- Sequencer tasks: `LmHandlerProcess` (stack), `Vcom` (`CMD_Process`, AT commands).
- `UTIL_TIMER` callbacks run in the RTC IRQ; low power through `UTIL_LPM` (stop mode when idle).

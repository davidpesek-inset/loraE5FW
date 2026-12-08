# Known issues

## Work in progress
- **Configuration profiles and `AT+PROFILE`** (three profiles: `PROFILE_DEFAULT`, `PROFILE_EU868`, `PROFILE_DEFAULT_CLASS_B`).
  The earlier version was tested on hardware 2026-11-23; the storage / boot redesign of 2026-12-08 ([decisions.md](decisions.md)) has no
  confirmed hardware test in the docs. Not implemented yet: the hash of the applied profile (EEPROM VA 16 is reserved).
  Consequence: a profile changed by a firmware update is not detected on a configured module.
- **Class B and Class C are not implemented.** `LORAMAC_CLASSB_ENABLED` is 1 (Class B to be implemented later), so `AT+CLASS=B` and the
  Class B profile (`PROFILE_DEFAULT_CLASS_B`) are accepted. At a boot of a configured module (`init_phase` DONE and activated) the profile is not
  applied again and the class is not requested again. `AT+CLASS=C` is accepted, but RxC is not reopened
  after a boot or an NVM store.
- **Cleanup of the inherited ST AT layer (2026-11-13): hardware test confirmed only for `AT+ID`, `AT+KEY` and `AT+PROFILE`** (2026-11-23). Removed commands and functions, `live_config` -> `eeprom_vars` ([decisions.md](decisions.md)): the rest of the cleanup has no confirmed hardware test.
- **Open question: `AT+DR` with ADR on.** With ABP and ADR on, uplinks stay at the minimum DR (DR0 in EU868) until the
  network sends the first `LinkADRReq` that raises the DR, whatever `AT+DR` / the profile `dr` says (`AT+DR=<non-zero>`
  still answers OK). Exception: a restored NVM context with the flag set. Details in [stack-constraints.md](stack-constraints.md).
  `PROFILE_EU868` uses DR0, so it is not affected.
- **Profile does not cover everything.** RX2 data rate and frequency are not part of a profile and cannot be set over AT.
  LDRO is neither stored nor applied (`AT+LW=LDRO` only echoes).
- **Configuration stops at the first failing step.** `profile_apply()` returns on the first failure (only the
  `DEBUG_PRINTF` of the failing function shows it); the module is then partly configured and the apply is repeated at the
  next boot (`AT+PROFILE?` shows PENDING).
- **Phase NONE: ADR and power are lost over a reset.** A context stored before any activation (activation NONE) is not
  counted as restored (`CtxRestoreDone` false): after a reset `LmHandlerConfigure()` / `LmHandlerJoin()` give ADR ON and the
  default TX power again. Decided, not fixed.
- **Flash wear.** NVM setters store also for an unchanged value, and any uplink changes the FCnt, so the CRCs differ and the
  next store writes the page (one 2 KB page erase per store). To be addressed by moving the EEPROM data into the NVM context later.
- **FCnt progress is lost on a power cycle.** The NVM context is stored only by `lw_nvm_store()` (NVM setters, `AT+KEY` / `AT+ID`, profile apply,
  TEST entry, `dev_reset()`), not after uplinks. A software reset keeps the progress (RAM copy, [persistence.md](persistence.md)), a power loss restarts the
  counter from the last stored value and an ABP network server with frame-counter checking drops the uplinks (observed). Open: decide when to save it
  (e.g. every N uplinks from the tx-done path), considering the wear above.
- **Lost NVM context is applied with default keys.** With `init_phase` 1 / 2 and a lost NVM context (flash page lost, or
  `lw_abp_deactivate()` followed by a store) the module is not activated at boot, so the profile is applied again
  (`INIT_PHASE_DONE` and not activated), but with the stack's default keys (se-identity.h) and a DevAddr from the chip UID
  (`GetDevAddr()`); the host has to set `AT+ID` / `AT+KEY` again.
- **Older firmware: not configured until `AT+PROFILE`.** A module without a valid profile ID (older firmware,
  `init_phase = 2`) is phase NONE: its restored context is activated and works, but the profile is not applied
  until the host sends `AT+PROFILE` once.
- **Mode depends on the MAC state.** `lw_mode_get()` = `LoRaMacIsStopped()`: any new code that stops
  the MAC outside `lw_mode_set()` (or a failed restart) makes the modem report TEST and refuse
  uplinks / NVM stores. See [stack-constraints.md](stack-constraints.md).
- **`lw_nvm_save_for_reset()` leaves the MAC halted** when the store was not possible: valid only right before the reset.
- **`lw_activate()` blocks up to 1 s** (`LW_ACTIVATE_TIMEOUT_MS`) in the caller (boot, `lw_send()`, `AT+MODE=LWABP`); it runs `LmHandlerProcess()`
  itself, other sequencer tasks wait.
- **Defaults between `LoRaWAN_Init()` and `auto_init_run()`.** `LmHandlerConfigure()` sets DC ON and public NET; `lw_boot_apply()`
  (first step of `auto_init_run()`) puts the EEPROM values (DR, DC, NET) back, also when not configured.
- **Keys in the log.** `print_config()` ([demo_funcs.c](../STM32CubeIDE/LoRaWAN/App/demo_funcs.c)) prints NwkSKey and
  AppSKey in clear at `VLEVEL_H`. Nothing calls it now; it leaks the keys only when a caller adds it.

## AT layer ([at-commands.md](at-commands.md))
- **Parser** ([lora_command.c](../STM32CubeIDE/LoRaWAN/App/lora_command.c)): `parse_cmd()` ignores the
  return value of `get`, so `AT+X?` never prints an error and commands without a query answer nothing.
  Command names are case-sensitive prefix matches (Seeed: case-insensitive). A line over 539 characters
  is split and the rest parsed as a new command. The RX timeout drops the line silently (Seeed prints
  `+AT: ERROR(-4)`).
- **Help strings out of date:** `AT+DR` (says 0..7, accepts 0..5 / EU868), `AT+ADR` (says 0|1, accepts
  ON/OFF).
- **Error mapping:** `AT_lw_error()` is used by `AT+CLASS`, `AT+MODE`, `AT+POWER`, `AT+CH`, `AT+DELAY`, `AT+ADR`, `AT+KEY`, `AT+ID`, `AT+LW=ULDL`; other handlers
  (`AT+DR`, `AT+LW=DC` / `NET`, `AT+WDT`, ...) still turn every failure into `AT_ERROR`.
- **Range checks:** `AT+RETRY` accepts 0..254 but `lw_send()` clamps to 1..15; `AT+PORT` accepts the
  reserved ports 224..255 (Seeed: 1..223); `AT+RTC` does not check the day against the month.
- **Mode checks:** `AT+TEST=RFCFG` works outside TEST mode (it only stores the config).
- **Downlink events:** `AT_event_receive()` prints `+EVT:` lines (its `return;` is commented out),
  although the other `AT_event_*` are muted because extra lines break the ESP driver's
  `get_modem_answer()`. Open question: intentional? It also uses the non-polling `AT_PRINTF`, so lines
  can be dropped when the trace buffer is full.
- **Seeed deviations:** `AT+WDT` defaults ON (Seeed: OFF); `AT+VER` without `?` gives `AT_ERROR`;
  `AT+LOG=DEBUG` prints an extra `LOG is debug` line.

## Persistence
- Other inherited ST setters (`AT+NWKKEY`, `AT+APPKEY`, ...) do not store the context: they reach flash only with the next
  store (any NVM setter, `AT+RESET`, ...). The two identity commands (`AT+KEY`, `AT+ID`) store the NVM context at once.
- Keys and DevAddr can be changed on an activated module with `AT+KEY` / `AT+ID` (MIB path). Not covered by the profile flow.
- `AT+LW=DC` / `AT+LW=NET` / `AT+DR` write EEPROM and the stack at once but no NVM; the stack values are reset by `LmHandlerConfigure()` at
  every boot and set again from `eeprom_vars` by `lw_boot_apply()`.
- In TEST mode every NVM setter (and `AT+KEY` / `AT+ID`) changes the value in RAM, answers an error and the change is lost when
  leaving TEST (the context saved at TEST entry is restored).
- **Vision gap (goal 4):** session keys and DevAddr are not callable as `lw_*` C functions; only `AT_key_set()` /
  `AT_id_set()` ([lora_at.c](../STM32CubeIDE/LoRaWAN/App/lora_at.c), MIB path, store at once) set them.

## Dead code / stale
- Unused on purpose (kept by the owner): `lw_abp_deactivate()` (lw_core.c), `print_config()` (demo_funcs.c). The linker map was not
  re-checked for this sync.
- OTAA leftovers without use for ABP: `AT+NWKKEY`, `AT+APPKEY`, `AT+DEUI`, `AT+JN1DL`, `AT+JN2DL`.
- Comment on `AT_test_rxlrpkt()` mentions `+TEST: LEN...`, which is commented out in `TST_RxPrint()`.

## Project / docs
- The git repo root is the project root. Open: move the Doxygen output (still `STM32CubeIDE/docs/html`) to `docs/api/`.
- HIL tests (`Tests/hil/`) mentioned in older notes are not present in the current layout.
- `archive/AT_COMMANDS_COMPARISON.md` is partly outdated; [at-commands.md](at-commands.md) is the
  current reference.

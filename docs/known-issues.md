# Known issues

## Work in progress
- **Configuration profiles and `AT+PROFILE`** (three profiles: `PROFILE_DEFAULT`, `PROFILE_EU868`, `PROFILE_DEFAULT_CLASS_B`).
  The earlier version was tested on hardware 2026-11-23; the storage / boot redesign of 2026-12-08 ([decisions.md](decisions.md)) has no
  confirmed hardware test in the docs. Not implemented yet: the hash of the applied profile (EEPROM VA 16 is reserved).
  Consequence: a profile changed by a firmware update is not detected on a configured module.
- **Class B is not implemented, Class C is not tested.** `LORAMAC_CLASSB_ENABLED` is 1 (Class B to be implemented later), so `AT+CLASS=B` and the
  Class B profile (`PROFILE_DEFAULT_CLASS_B`) are accepted. At a boot of a configured module (`init_phase` DONE and activated) the profile is not
  applied again and the class is not requested again. Class C: RxC is reopened by `lw_mac_resume()` after a store, the boot and TEST -> LWABP
  ([stack-constraints.md](stack-constraints.md)); not tested on hardware yet. A Class C downlink that arrives during a store is lost (not detectable).
  Every NVM setter store (and `AT+KEY` / `AT+ID`) can now return busy (`AT_BUSY_ERROR`) while a Class B window is open (beacon acquisition,
  beacon, ping or multicast slot): the host must retry.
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
- **Persistence redesign of 2026-12-09 (FCnt reserve, two NVM pages, store after network changes, `Done` after the store) is not tested on
  hardware** (scratch build only). Decision: [decisions.md](decisions.md); description: [persistence.md](persistence.md).
- **Flash wear.** NVM setters store also for an unchanged value; every store that writes erases one 2 KB page (alternating A / B, so each page takes
  half of the stores), and `lw_nvm_check()` adds a store after an uplink whenever the network changed the configuration. The FCnt reserve is one EEPROM
  write per 5 uplinks (EEPROM emulation cleans up by itself). To be addressed by moving the EEPROM data into the NVM context later.
- **`lw_nvm_check()` stores more than the network's changes.** The configuration CRCs include NbTrans and the "DR changed by LinkADRReq" flag:
  an ADR backoff (the stack sets NbTrans to 1) and a `LinkADRReq` that raises the DR are stored now. Consequences: `AT+REPT` can be lost (NbTrans
  is 1 after a reboot), and the stored flag makes the stack use the EEPROM DR after a reboot (see "Open question: `AT+DR` with ADR on").
- **A context that cannot be restored runs with the default identity.** When the context fails the CRC checks (e.g. the `LoRaMacNvmData_t` layout changed
  with a firmware update) the stack starts with its defaults, like a lost context (next item).
- **Accepted risk: an EEPROM erase can restore the older NVM page and reuse FCnt.** `eeprom_init()` erases the EEPROM when `EE_Init()` fails and initialises it again:
  settings, the NVM page index (VA 114) and the FCnt reserve (VA 113) are lost, the NVM pages stay. Page A is restored, even if page B was newer, and
  the uplink counter can go back (a network server rejects the counters as replays). It needs a flash hardware fault, a wrong configuration or real
  corruption (ST's `EE_Init()` repairs power cuts itself), so there is no handling (no content-based page choice) and nothing is reported
  ([decisions.md](decisions.md)). Not tested on a device.
- **Accepted risk: EEPROM unusable after the erase and retry: undefined behaviour.** When `EE_Format()` / the second `EE_Init()` fails, `eeprom_init()`
  returns the error, nobody looks at it, and the code reads and writes the EEPROM emulation as usual (no availability guard). Reads may fail or give
  `EE_NO_DATA` (the default profile values stay, including the UART baud rate); writes fail, so `AT+PROFILE` / setters most likely return `AT_ERROR`,
  no NVM store (the page index cannot be written) and no uplink (the FCnt reserve cannot be written). No reduced mode and no message to the host
  ([decisions.md](decisions.md)). Not tested on a device.
- **EEPROM loss restores page A.** EE_VA_NVM_PAGE missing = page A: if the EEPROM is lost while page B was current, an older context is restored
  (FCnt reserve lost too: the counter can restart from the stored value). Page B and the option bytes (flash protection of `0x0803F800`) were
  not checked on a device.
- **`AT+LW=ULDL` in TEST mode** writes the FCnt reserve to EEPROM (`lw_fcnt_reserve_reset()`) before the store is refused, while the counter change in
  RAM is lost when leaving TEST.
- **The ESP driver must accept the new order**: downlink `+EVT` lines come before `+MSGHEX: Done` / `+CMSGHEX: ACK Received, Done` (earlier after it).
- **Counter skip.** After every boot the uplink counter skips up to 6 values (FCnt reserve), also after `AT+RESET`; a network server that
  tolerates gaps in the counter is required (not checked against a server).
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
- **`lw_activate()` blocks up to 1 s** (`LW_ACTIVATE_TIMEOUT_MS`) in the caller (boot, `AT+MODE=LWABP`); it runs `LmHandlerProcess()`
  itself, other sequencer tasks wait.
- **Defaults between `LoRaWAN_Init()` and `auto_init_run()`.** `LmHandlerConfigure()` sets DC ON and public NET; `lw_boot_apply()`
  (first step of `auto_init_run()`) puts the EEPROM values (DR, DC, NET) back, also when not configured.
- **Keys in the log.** `print_config()` ([demo_funcs.c](../STM32CubeIDE/Modem/debug/demo_funcs.c)) prints NwkSKey and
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

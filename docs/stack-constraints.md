# Stack constraints

Behaviour of the ST middleware (LmHandler / LoRaMac, `STM32CubeIDE/Libs/Middlewares/Third_Party/LoRaWAN/`)
that our code depends on. It is not visible from our code; ignoring it causes regressions.
**Read before changing `lw_*`, `lora_app.c` or the boot sequence.**

## Configuration and boot
- `LmHandlerConfigure()` (from `LoRaWAN_Init()` in [lora_app.c](../STM32CubeIDE/LoRaWAN/App/lora_app.c))
  restores the NVM context, then **overwrites DC (region default ON) and NET (public)**. This
  happens every boot and on TEST → LWABP. `lw_boot_apply()` ([lw_config.c](../STM32CubeIDE/Modem/lw/lw_config.c))
  puts the EEPROM DR / DC / NET back: it is the first step of `auto_init_run()` ([boot.md](boot.md)) and the last step of
  `LoRaWAN_Reconfigure()` (TEST → LWABP).
- **Restore order.** `LmHandlerConfigure()` first tries the stack's **RAM copy** (`NvmBackup`;
  `MIB_NVM_CTXS` set, which checks the group CRCs). On success `CtxRestoreDone = true` **without any activation check**.
  Only when the RAM copy is invalid it calls `OnRestoreContextRequest` (our `lw_nvm_read()`, the current of the two flash pages `0x0803F000` / `0x0803F800`, [persistence.md](persistence.md)); then
  `CtxRestoreDone` is true only if the restored activation is not NONE. The RAM copy survives a reset without power loss
  (watchdog, `NVIC_SystemReset()`). `LoRaMacHalt()` (so `LmHandlerHalt()` too) copies the current context into it;
  `RestoreNvmData()` (LoRaMac.c) **zeroes it after a restore**. `lw_ctx_from_ram()` tells which path ran (`lw_nvm_read()` not called).
- **`forceRejoin = true` is required.** `LmHandlerJoin(ABP, forceRejoin)` skips the MLME join request when
  `CtxRestoreDone` is true and `forceRejoin` is false. A context restored from the RAM copy can be not activated while
  `CtxRestoreDone` is true, so `lw_activate()` always passes `true`. The ABP join does not reset FCnt or the MAC parameters.
- `LmHandlerJoin(ABP)` sets the MIB activation ABP **before** the MLME join request: `LmHandlerJoinStatus()` is SET at once, but
  the join confirm (`OnJoinRequest`, followed by the request of the default class A) comes from `LmHandlerProcess()` after a 10 ms
  pending timer, and `LoRaMacIsBusy()` is already false in the timer IRQ before that. `lw_activate()` therefore waits for the
  confirm (`lw_join_confirm()`) by running `LmHandlerProcess()` itself (at most `LW_ACTIVATE_TIMEOUT_MS`); a class set earlier would be overwritten.
- **ABP + ADR forces the minimum DR.** In `LoRaMacMcpsRequest()` (LoRaMac.c), `CheckForMinimumAbpDatarate()` is true with ABP,
  ADR on and `ChannelsDatarateChangedLinkAdrReq` false; the uplink DR is then the region minimum (DR0 in EU868), not the
  DR set by `AT+DR` / the profile. The flag is set when a `LinkADRReq` raises the DR, cleared by the ABP activation
  (`LoRaMacMlmeRequest()` join with ABP) and by `ResetMacParameters()`, and is part of the NVM context. With ADR on a non-zero `AT+DR` or profile `dr` therefore has
  no effect on uplinks until the network has raised the DR. An NVM store made for another reason can include the learned
  DR and the flag; boot still overwrites the DR from EEPROM, but a restored flag = true means the EEPROM DR is then
  actually used.
- After `LoRaMacInitialization()` the MAC is stopped. It is started by `LmHandlerJoin()` or, with
  an activated restored context, by `LmHandlerConfigure()` itself. Without an activated restored context
  `LoRaWAN_Init()` starts it explicitly (`LoRaMacStart()` at its end), see "Working mode" below.

## ABP activation
- Restored activated ABP context ⇒ the device is "joined" right after boot. `LmHandlerSetKey()`,
  `LmHandlerSetDevAddr()`, `LmHandlerSetNetworkID()`, `LmHandlerSetActiveRegion()` are then refused:
  call `lw_abp_deactivate()` ([lw_core.c](../STM32CubeIDE/Modem/lw/lw_core.c)) first.
- ABP activation (`lw_activate()` → `LmHandlerJoin(ABP, true)`): only when `CtxRestoreDone` is false
  it writes DR / power from `LmHandlerParams` (our setters keep them in sync; `lw_boot_apply()` runs before, so the EEPROM DR is the
  default DR). It re-enables the default channels 0–2 and, at the join confirm, resets the class to `DefaultClass` (A).
  No `ResetMacParameters()`.
- Class B / C only after the activation. Class C reception is reopened after a halt / restart by `lw_mac_resume()` (see NVM context below;
  not tested on hardware, [known-issues.md](known-issues.md)).

## Working mode (LWABP / TEST)
- There is no mode flag: `lw_mode_get()` ([lw_core.c](../STM32CubeIDE/Modem/lw/lw_core.c)) =
  `LoRaMacIsStopped()` (stopped = TEST). LoRaMac must therefore run in every LWABP state, also when
  not activated, and be stopped only in TEST.
- Keep it that way: `LoRaMacStart()` / `LoRaMacStop()` / `LmHandlerHalt()` are called only from `lw_mode_set()`,
  `LoRaWAN_Init()`, `lw_nvm_save_for_reset()` (halt right before a reset), `LmHandlerJoin()` (via `lw_activate()`) and the synchronous
  stop + start inside `LmHandlerNvmDataStore()` (`LmHandlerHalt()` always stops the MAC, `NvmDataMgmtStoreEnd()` always starts it again).
  `lw_nvm_save_for_reset()` leaves the MAC halted: call it only right before `NVIC_SystemReset()`.
- In TEST nothing restarts the MAC: `lw_nvm_store()` and `lw_activate()` refuse, `lw_send()` checks the mode before
  `LmHandlerSend()`, the only `LmHandlerJoin()` caller is `lw_activate()`.
- TEST → LWABP (`lw_mode_set(0)`): `TST_stop()`, `LoRaWAN_Reconfigure()` (`LmHandlerConfigure()` restores the context from the RAM copy
  taken at TEST entry and restarts the MAC for an activated context), `LoRaMacStart()` if still stopped, then `lw_activate()`
  (no-op when activated; with or without a profile), then `lw_mac_resume()` (restored Class C: `LoRaMacStart()` does not reopen RxC).
- LWABP → TEST (`lw_mode_set(1)`): busy check, `lw_nvm_store()` first (flash then holds the FCnt progress: a power cycle in TEST
  restores from flash), then `LmHandlerHalt()` (refreshes the RAM copy) + `LoRaMacStop()`.

## NVM context
- Flash is written only by `lw_nvm_store()` (there is no dirty flag): `LmHandlerNvmDataStore()` halts the MAC, the stack decides
  from its group CRCs (`LoRaMacHandleNvm()` sets `NvmNotifyFlags`; `NvmDataMgmtStoreBegin()` returns `NVM_DATA_NO_UPDATED_DATA`
  when none is set and `LmHandlerNvmDataStore()` then returns `LORAMAC_HANDLER_NVM_DATA_UP_TO_DATE` = OK, no flash write),
  calls the store callback (`lw_nvm_write()` → `FLASH_IF_Write()`, which erases the page itself) and restarts the MAC.
- The stack clears its change flags at the end of a store, also after a failed one: `lw_nvm_store()` then flags all groups again
  (`NvmDataMgmtEvent()`), so the next store writes everything. `lw_nvm_store_all()` flags all groups first (forced write).
- Refused by `lw_nvm_store()`: TEST mode (`NvmDataMgmtStoreEnd()` calls `LoRaMacStart()` and would restart the MAC), LoRaMac busy
  and an `lw_send()` uplink in progress (during a confirmed uplink `NbTrans` holds the retry count), and an open Class B window:
  `LoRaMacClassBIsBeaconExpected()` (includes a pending beacon acquisition), `LoRaMacClassBIsPingExpected()`, `LoRaMacClassBIsMulticastExpected()`
  (`LoRaMacIsBusy()` does not cover them; all false without Class B). The halt's radio sleep would cut off that reception.
- Any FCnt change makes the CRCs differ, so a store after an uplink always writes flash. The configuration check after an uplink
  (`lw_nvm_check()`) therefore compares only the configuration CRCs (`MacGroup2`, `RegionGroup2`) and `ChannelsTxPower`, not the FCnt group.
- The store's halt stops Class B beaconing and puts the radio to sleep (closes Class C reception): `LmHandlerNvmDataStore()` halts LoRaMac
  (`LoRaMacHalt()`), `LoRaMacStart()` in `NvmDataMgmtStoreEnd()` only marks the MAC idle (RxSlot = RX_SLOT_WIN_CLASS_C). Beaconing is resumed
  by the stack only after the next uplink (`LoRaMacClassBResumeBeaconing()` in LoRaMac.c), Class C reception is reopened only at the end of the next `LoRaMacProcess()`.
  `lw_nvm_store()` therefore calls `lw_mac_resume()` ([lw_core.c](../STM32CubeIDE/Modem/lw/lw_core.c)) right after `LmHandlerNvmDataStore()` on every path
  (also when nothing was stored). The same applies after `LmHandlerConfigure()` + `LoRaMacStart()`: `lw_mac_resume()` is also called at the end of
  `auto_init_run()` and by `lw_mode_set(0)` when leaving TEST.
- `lw_mac_resume()`: does nothing in TEST mode or while `LoRaMacIsBusy()`. Class B: `LoRaMacClassBResumeBeaconing()` (no-op unless beaconing was halted).
  Class C: reads `MIB_RXC_CHANNEL` and sets the same value back; `LoRaMacMibSetRequestConfirm()` then does `Radio.Sleep()` + `OpenContinuousRxCWindow()`
  (only in Class C and activated); the context does not change. Class A: nothing.
- Remaining risk: a Class C downlink that arrives while the store runs is lost (not detectable).
- A store while not activated saves the activation as NONE.

## Order at the end of an uplink
- Within one `LoRaMacProcess()` run: the request events (`McpsConfirm()` in LmHandler.c → `OnTxData()`) come first, then the indication events
  (`McpsIndication()` → `OnRxData()`), then `LoRaMacHandleNvm()`, which updates the group CRCs. `OnTxData()` therefore runs **before** the downlink is
  reported and **before** the CRCs reflect network changes: `OnTxData()` only posts the sequencer task `lw_tx_finish()`, which runs after
  `LoRaMacProcess()` (NVM check, then the `Done` report). A check inside `OnTxData()` would compare stale CRCs.
- `MlmeConfirm()` also calls `OnTxData()` (`IsMcpsConfirm` = 0): our code acts on `IsMcpsConfirm != 0` only.
- The stack sends uplinks itself (e.g. an empty frame after a confirmed downlink): they also give an MCPS confirm, so `lw_fcnt_reserve()` runs for
  them, while `lw_tx_done()` ignores them (`lw_tx_active` not set). A newer `lw_send()` uplink is not ended by a task posted by such an uplink
  (`lw_tx_finish()` ends only a pending report).
- The FCnt reserve (EEPROM) is written before the uplink and in `OnTxData()`, never from the radio IRQ; an EEPROM write may erase flash and stall the CPU.

## API usage
- Use `LoRaMacIsBusy()`, never `LmHandlerIsBusy()`: the latter starts a join when not activated.
- `UTIL_TIMER` callbacks run in the RTC IRQ: do LoRaWAN calls from a `UTIL_SEQ` task.
- `lw_activate()` runs `LmHandlerProcess()` in a loop (not `UTIL_SEQ_Run()`, which could re-enter `CMD_Process`): it is called from
  the boot, from `lw_send()` and from `AT+MODE` handlers, up to 1 s.
- TEST mode stops the MAC (`LmHandlerHalt()` + `LoRaMacStop()` in `lw_mode_set()`); the RF test
  functions in `test_rf.c` replace the radio callbacks, so leaving TEST needs `LoRaWAN_Reconfigure()`.
- [lw_options.c](../STM32CubeIDE/Modem/lw/lw_options.c) holds strong definitions of middleware weak
  hooks: it must be linked as an object file, not from a static library (a weak symbol already
  resolved is not replaced by a library member).

# SDK surface of SWBF3 (Wii r2.91120a) against wiikit's runtime

Generated 2026-12-06. Read-only study; nothing in the build tree or C:\Games was touched.

## 0. How to read this

Sources
- Symbol table: `swbf3-revival/dumps/symbols/guest_symbols_r2.91120a.tsv`, 29,630 rows. About 990 distinct names are SDK functions under their canonical name; the rest is game code, MSL/libc, Havok and auto-labelled `sub_`/`calls_` entries. Unnamed SDK code may exist, so every count below is a floor.
- Call sites: counted from the recompiler's own output (`swbf3-recomp/build/recomp/recomp_*.cpp`, direct `bl` only: 124,899 call sites over 14,196 targets). The number in brackets after a name is the count of call sites whose caller is not itself SDK code (game, engine, nw4hbm/homebutton, Havok). No number: reached only from SDK code or through pointers. Vtable and callback calls are invisible. That build tree belongs to another agent and may change.
- wiikit: clone at `SWBF3_work/wiikit_ref`, commit a60fb59 (same commit as `swbf3-recomp/third_party/wiikit`). Files under `runtime/`.
- Game strings: `SWBF3_work/recomp/main.dol` (7,585,792 bytes), path strings only.

How wiikit works, which decides what "implemented" means (header comments of runtime/os.cpp, hw.cpp, ios.cpp)
1. Only about 66 SDK functions are replaced, listed in `runtime/hooks.txt` and bound by name (`ppc_hook`, core.cpp:76). A name the game lacks is skipped. For this game 43 bind and 23 do not (section 2).
2. Everything else in the SDK (OS, DVD, VI, GX, AX, AI, DSP, EXI, SI, IPC, IOS_*, ISFS, NAND, SC, MEM, ARC, DB) runs as recompiled game code against emulated hardware: registers at 0xCC000000/0xCD000000 (hw.cpp), the GX command stream (gx.cpp), the AX mixer (ax.cpp), and IOS in high-level emulation behind the IPC registers (ios.cpp). "Implemented" for these libraries means the device underneath is modelled, not that the function is replaced.
3. Status words: HOOKED (replaced), HW-MODELLED (SDK runs, device emulated), PARTIAL, MISSING (open or access fails, or register is read-back only), N/A.

## 1. Totals

| Library | Named SDK functions |
|---|---|
| GX | 169 (99 used outside the SDK) |
| OS (incl. __OS*) | 167 (36) |
| TRK (MetroTRK debugger stub, linked, unused by game) | 97 |
| AX | 62 (16) |
| DVD (incl. DVDLow, __DVD) | 61 (22) |
| WPAD / KPAD / WUD / BTA / BTE | 47 / 6 / 26 / 21 / 2 |
| VI | 33 (7) |
| NAND / ISFS | 31 (12) / 24 |
| SC | 28 (8) |
| PPC helpers | 23 |
| DB | 19 |
| EXI / SI / PAD | 16 / 7 / 13 |
| MEM (expheap, allocator) | 16 (6) |
| IPC / IOS_ / ESP | 14 / 14 / 7 |
| AXFX / AI / DSP | 11 / 10 / 9 |
| ARC / LC / DC / IC | 11 / 7 / 6 / 3 |
| NWC24 | 6 |
| PSMTX / PSVEC / C_MTX | 9 / 4 / 2 |
| SO, NHTTP, NCD, KD, SSL, WD, TPL, CARD, ARQ/ARAM, USB (OH), MusyX (SND/MIX/SYN) | 0 (no symbol) |

Absent as libraries in this build: CARD, ARQ/ARAM (GameCube), SO/socket, NHTTP, SSL, WD, TPL, MusyX (sound goes through AX via the engine's `hw*` and `sound::` layers). The Home Button Menu is present as the `homebutton_*` (84) and `nw4hbm_*` C++ classes plus `/homebtn*.arc` strings, not under an HBM* name.

## 2. wiikit hooks against this game

hooks.txt names 66 functions. The recompiler run (`build/recomp_run1.log`) reports 43 bound and 23 with no symbol.

Bound (43): OSLoadContext, OSSaveContext, OSCreateThread, __write_console, PPCHalt, OSFatal, OSReturnToMenu, OSShutdownSystem, __OSReboot, __AIDHandler, RealMode, WPADInit, WPADRegisterAllocator, WPADGetStatus, WPADProbe, WPADDisconnect, WPADSetAutoSamplingBuf, WPADRead, WPADGetDataFormat, WPADSetSamplingCallback, WPADControlDpd, WPADIsDpdEnabled, WPADGetDpdSensitivity, WPADGetAccGravityUnit, WPADSetConnectCallback, WPADSetExtensionCallback, WPADSetSimpleSyncCallback, WPADControlMotor, WPADEnableMotor, WPADIsMotorEnabled, WPADControlSpeaker, WPADIsSpeakerEnabled, WPADCanSendStreamData, WPADSendStreamData, WPADGetSpeakerVolume, WPADSetSpeakerVolume, WPADGetSensorBarPosition, WPADGetInfoAsync, WPADSaveConfig, KPADInit, KPADRead, KPADSetAccParam, __VIRetraceHandler.

No symbol in this game (23, harmless): OSRestart, RSOLinkListFixed, RSOUnLinkList (no RSO: one DOL), WPADSetAutoSleepTime, WPADResetAutoSleepTimeCount, WPADGetLatestIndexInBuf, WPADSetDataFormat, WPADSetCallbackByKPAD, WPADIsUsedCallbackByKPAD, WPADStartFastSimpleSync, WPADStopSimpleSync, WPADGetRadioSensitivity, WPADGetInfo, KPADInitEx, KPADReset, KPADReadEx, KPADSetPosParam, KPADSetConnectCallback, KPADEnableDPD, KPADDisableDPD, KPADGetSensorHeight, KPADIsEnableAimingMode, kpad_wpad_status.

Consequence: this is an early KPAD/WPAD (it calls WPADiSendData and WPADiClearQueue itself; no *Ex forms). wiikit's KPAD hooks cover KPADInit, KPADRead and KPADSetAccParam only (WPAD section below).

## 3. Per library

Notation: `name*` = hooked by wiikit, `name(n)` = n call sites outside the SDK.

### OS (167 named, 36 with a call site outside the SDK)
OSAllocFromHeap OSAllocFromMEM1ArenaLo OSCancelAlarm(14) OSCancelThread OSClearContext OSCreateAlarm(8) OSCreateThread*(2) OSDefaultExceptionHandler OSDisableInterrupts(60) OSDisableScheduler OSDumpContext OSEnableInterrupts OSEnableScheduler OSExceptionInit OSExceptionVector OSExitThread OSFatal* OSFreeToHeap OSGetAlarmUserData(3) OSGetAppGamename OSGetAppType OSGetArenaHi OSGetArenaLo OSGetConsoleSimulatedMem1Size OSGetConsoleSimulatedMem2Size OSGetConsoleType OSGetCurrentContext OSGetCurrentThread OSGetFontTexel OSGetMEM1ArenaHi(2) OSGetMEM1ArenaLo(2) OSGetMEM2ArenaHi OSGetMEM2ArenaLo(1) OSGetPhysicalMem1Size OSGetPhysicalMem2Size OSGetResetCode OSGetSaveRegion OSGetStackPointer(2) OSGetTick(3) OSGetTime(7) OSGetWirelessID OSInit(1) OSInitContext(1) OSInitMessageQueue(1) OSInitMutex(1) OSInitThreadQueue OSJamMessage OSJoinThread OSLoadContext* OSLoadFont OSLockMutex(3) OSPanic(5) OSPlayTimeIsLimited OSProtectRange(1) OSReceiveMessage(1) OSRegisterShutdownFunction OSRegisterVersion(1) OSReport(120) OSResetSystem OSRestoreInterrupts(62) OSResumeThread(2) OSReturnToMenu* OSSaveContext* OSSaveFPUContext OSSendMessage OSSetAlarm(7) OSSetAlarmTag OSSetAlarmUserData(7) OSSetArenaHi OSSetArenaLo OSSetCurrentContext OSSetErrorHandler(1) OSSetFontEncode OSSetMEM1ArenaHi OSSetMEM1ArenaLo(2) OSSetMEM2ArenaHi OSSetMEM2ArenaLo(1) OSSetPeriodicAlarm(3) OSSetPowerCallback OSSetResetCallback OSSetWirelessID OSShutdownSystem* OSSleepThread(1) OSSleepTicks(1) OSSuspendThread OSSwitchFPUContext OSSwitchFiber OSSwitchFiberEx OSTicksToCalendarTime OSUTF16to32 OSUTF32toANSI OSUTF32toSJIS OSUTF8to32 OSUnlockMutex(3) OSWakeupThread __OSBootDolSimple __OSCacheInit(1) __OSCallShutdownFunctions __OSClearRTCFlags __OSContextInit __OSCreateNandbootInfo __OSDBIntegrator __OSDBJump __OSDefaultPowerCallback __OSDefaultResetCallback __OSDispatchInterrupt __OSEnableBarnacle __OSFPRInit(1) __OSGetDIConfig __OSGetEffectivePriority __OSGetExceptionHandler __OSGetExecParams __OSGetIOSRev __OSGetIPCBufferHi __OSGetIPCBufferLo __OSGetInterruptHandler __OSGetPlayTime __OSGetRTCFlags __OSGetSystemTime __OSHotReset __OSHotResetForError __OSInitAlarm __OSInitAudioSystem __OSInitIPCBuffer __OSInitMemoryProtection __OSInitNet __OSInitPlayTime __OSInitSTM __OSInitSram __OSInitSystemCall __OSInterruptInit __OSLaunchMenu __OSLoadFPUContext __OSMaskInterrupts __OSModuleInit __OSPSInit(1) __OSPlayTimeAlarmExpired __OSPlayTimeFadeLastAIDCallback __OSPlayTimeRebootThread __OSPromoteThread __OSReadROM(2) __OSReadStateFlags __OSReboot* __OSReschedule __OSReturnToMenu __OSReturnToMenuForError __OSSaveFPUContext __OSSetExceptionHandler __OSSetInterruptHandler __OSSetVIForceDimming __OSShutdownDevices __OSShutdownToSBY __OSStartPlayRecord __OSStateEventHandler __OSStopAudioSystem __OSStopPlayRecord __OSSyncSram __OSThreadInit __OSTimeToSystemTime __OSUnRegisterStateEvent __OSUnhandledException __OSUnlockAllMutex __OSUnmaskInterrupts __OSVIDimReplyHandler __OSWriteExpiredFlag __OSWriteNandbootInfo __OSWriteStateFlags

Status
- Scheduler, mutexes, message queues, alarms, heaps, interrupt dispatch, exception init: HW-MODELLED, recompiled unchanged over host threads. Only OSLoadContext, OSSaveContext and OSCreateThread are replaced (os.cpp header). Timebase, decrementer and MSR[EE] come from ppc_timebase, ppc_mtdec and the poll at loop back-edges.
- OSInit's direct callees (from the recompiled body): __OSGetSystemTime, __OSGetExecParams, PPCMtmmcr0/1, PPCMtpmc1-4, PPCMthid4, PPCDisableSpeculation, PPCSetFpNonIEEEMode, OSSet/Get MEM1 and MEM2 arena, __OSInitIPCBuffer, OSExceptionInit, __OSInitSystemCall, __OSInitAlarm, __OSModuleInit, __OSInterruptInit, __OSContextInit, __OSCacheInit, EXIInit, SIInit, __OSInitSram, __OSThreadInit, __OSInitAudioSystem, __OSInitMemoryProtection, ReportOSInfo, EnableMetroTRKInterrupts, ClearArena, ClearMEM2Arena, IPCCltInit, __OSInitSTM, SCInit, SCCheckStatus, __OSInitNet, DVDInit, DVDInquiryAsync, __DVDCheckDevice, __OSInitPlayTime, __OSStartPlayRecord. Each has a device model below; the weak spots are flagged in section 6.
- OSReport has 359 call sites and __write_console is hooked, so the game's own log reaches the host: the best boot-debugging aid.
- Risk: low. Watch __OSInitNet (NWC24, below), __OSStartPlayRecord and __OSWriteStateFlags (NAND files under /title/00000001/00000002/data), EnableMetroTRKInterrupts and EnableEXI2Interrupts (register writes that read back).

### GX (169 named, 99 with a call site outside the SDK)
GXAbortFrame(1) GXBegin(22) GXCPInterruptHandler GXClearBoundingBox GXClearGPMetric GXClearVtxDesc(9) GXCopyDisp(2) GXCopyTex(6) GXDisableBreakPt(2) GXEnableBreakPt(1) GXEnableTexOffsets GXFinishInterruptHandler GXFlush(4) GXGetFifoPtrs(4) GXGetGPFifo(4) GXGetGPStatus(1) GXGetTexBufferSize(17) GXGetTexObjData GXGetTexObjFmt(1) GXGetTexObjHeight(2) GXGetTexObjLODAll(1) GXGetTexObjMipMap GXGetTexObjUserData(1) GXGetTexObjWidth(2) GXGetTexObjWrapS(5) GXGetTexObjWrapT(5) GXGetViewportv GXGetYScaleFactor(1) GXInit(1) GXInitFifoBase GXInitFogAdjTable(1) GXInitLightAttn(3) GXInitLightAttnA(1) GXInitLightAttnK(3) GXInitLightColor(5) GXInitLightDir(1) GXInitLightPos(5) GXInitLightSpot(2) GXInitTexCacheRegion GXInitTexObj(8) GXInitTexObjCI(2) GXInitTexObjLOD(19) GXInitTexObjTlut(1) GXInitTexObjWrapMode(2) GXInitTlutObj(4) GXInitTlutRegion(1) GXInvalidateTexAll(9) GXInvalidateVtxCache(4) GXLoadLightObjImm GXLoadLightObjIndx GXLoadNrmMtxImm(1) GXLoadNrmMtxIndx3x3(3) GXLoadPosMtxImm(5) GXLoadPosMtxIndx(3) GXLoadTexMtxImm(3) GXLoadTexObj(3) GXLoadTexObjPreLoaded GXLoadTlut(4) GXPixModeSync(13) GXPokeAlphaMode GXPokeAlphaRead GXPokeAlphaUpdate GXPokeBlendMode GXPokeColorUpdate GXPokeDither GXPokeDstAlpha GXPokeZMode GXSetAlphaCompare(3) GXSetAlphaUpdate(1) GXSetArray GXSetBlendMode(10) GXSetBreakPtCallback GXSetCPUFifo GXSetChanAmbColor GXSetChanCtrl(18) GXSetChanMatColor(1) GXSetClipMode GXSetCoPlanar GXSetColorUpdate GXSetCopyClamp GXSetCopyClear(1) GXSetCopyFilter(2) GXSetCullMode(2) GXSetCurrentMtx(3) GXSetDispCopyDst(1) GXSetDispCopyFrame2Field GXSetDispCopyGamma(2) GXSetDispCopySrc(1) GXSetDispCopyYScale(1) GXSetDither GXSetDrawDoneCallback GXSetDrawSync(6) GXSetDrawSyncCallback(1) GXSetDstAlpha GXSetFieldMask GXSetFieldMode GXSetFog(12) GXSetFogRangeAdj(1) GXSetGPFifo GXSetGPMetric(1) GXSetIndTexCoordScale(1) GXSetIndTexMtx(4) GXSetIndTexOrder(8) GXSetLineWidth(1) GXSetMisc GXSetNumChans(9) GXSetNumIndStages(8) GXSetNumTevStages(10) GXSetNumTexGens(9) GXSetPixelFmt(2) GXSetPointSize GXSetProjection(3) GXSetProjectionv GXSetScissor(1) GXSetScissorBoxOffset GXSetTevAlphaIn(12) GXSetTevAlphaOp(6) GXSetTevColor(3) GXSetTevColorIn(12) GXSetTevColorOp(6) GXSetTevColorS10(7) GXSetTevDirect(17) GXSetTevIndirect(1) GXSetTevKAlphaSel(5) GXSetTevKColor(29) GXSetTevKColorSel(35) GXSetTevOp(5) GXSetTevOrder(17) GXSetTevSwapMode(47) GXSetTevSwapModeTable(40) GXSetTexCoordGen2(7) GXSetTexCopyDst GXSetTexCopySrc GXSetTexRegionCallback GXSetTlutRegionCallback(1) GXSetViewport(1) GXSetViewportJitter GXSetVtxAttrFmt(24) GXSetVtxAttrFmtv GXSetVtxDesc(24) GXSetZCompLoc GXSetZMode(1) GXSetZScaleOffset GXSetZTexture(8) GXTokenInterruptHandler __GXAbort __GXCalculateVLim __GXCleanGPFifo __GXDefaultTexRegionCallback __GXDefaultTlutRegionCallback __GXFifoInit __GXFlushTextureState __GXInitGX __GXInitRevisionBits __GXIsGPFifoReady __GXPEInit __GXSaveFifo __GXSendFlushPrim(1) __GXSetDirtyState(1) __GXSetIndirectMask __GXSetMatrixIndex __GXSetProjection __GXSetSUTexRegs __GXSetTmemConfig __GXSetVAT __GXSetVCD __GXSetViewport __GXShutdown __GXUpdateBPMask

Status: HW-MODELLED, mature. The GX library runs recompiled and writes the FIFO through the write-gather pipe at 0xCC008000. gx.cpp parses CP/XF/BP loads, display lists, vertex formats and arrays, TMEM, token and draw-done interrupts and FIFO breakpoints; video.cpp and gxshader.cpp draw with OpenGL 4.5 on SDL3. Sibling ports (Conduit 2, The Last Story, Crystal Bearers) exercised indirect texturing, fog, EFB copies into RAM and thousands of draws a frame.
Risk: boot low, rendering fidelity medium. Worth a visual check: GXSetTevIndirect and GXSetIndTex* (indirect), GXLoadTlut and GXInitTexObjCI (palettes), GXSetZTexture, GXCopyTex (EFB to texture), GXSetFog and GXSetFogRangeAdj, GXInitLight* with GXLoadLightObjImm. Never used outside the SDK: the GXPoke* EFB writes, GXSetBreakPtCallback, GXSetDrawDoneCallback, GXSetCPUFifo/GXSetGPFifo (only inside GXInit), GXLoadTexObjPreLoaded (gx.cpp warns that preloaded TMEM textures are not modelled). gx.cpp logs "unknown command" and loses the stream if it meets an opcode it lacks.

### VI (33 named, 7 with a call site outside the SDK)
VIConfigurePan VIFlush(3) VIGetCurrentLine VIGetDTVStatus VIGetNextField VIGetRetraceCount VIGetTvFormat(2) VIInit(1) VISetBlack(3) VISetNextFrameBuffer(2) VISetPostRetraceCallback VISetPreRetraceCallback(2) VISetRGBModeImm VISetTimeToDimming VISetTrapFilter VIWaitForRetrace(2) __VIDisplayPositionToXY __VIInit __VIResetRFIdle __VIRetraceHandler* __VISendI2CData __VISetCGMS __VISetClosedCaption __VISetFilter4EURGB60 __VISetGamma __VISetGammaImm __VISetMacrovision __VISetRGBModeImm __VISetRGBOverDrive __VISetRevolutionModeSimple __VISetTrapFilter __VISetWSS __VISetYUVSEL

Status: HW-MODELLED (hw.cpp: retrace interrupts DI0-DI3, beam position, I2C to the AV encoder answers ACK). __VIRetraceHandler is hooked to run the Remotes' connect and extension callbacks after it. TV mode (0x800000CC) comes from the disc region (boot.cpp). Risk: low; VIGetTvFormat (2 outside sites) and VISetNextFrameBuffer (2) depend on `disc/region.bin` or the game id letter.

### AI, DSP, AX, AXFX
AI (10 named, 3 with a call site outside the SDK): AICheckInit(1) AIGetDMABytesLeft AIGetDMAStartAddr AIInit(1) AIInitDMA AIRegisterDMACallback(1) AIStartDMA __AICallbackStackSwitch __AIClockInit __AIDHandler*
DSP (9 named, 0 with a call site outside the SDK): DSPAddTask DSPAssertTask DSPCheckInit DSPCheckMailFromDSP DSPCheckMailToDSP DSPInit DSPReadMailFromDSP DSPSendMailToDSP __DSPHandler
AX (62 named, 16 with a call site outside the SDK): AXAcquireVoice(3) AXFreeVoice(4) AXGetAuxAReturnVolume(1) AXGetAuxBReturnVolume(1) AXGetAuxCReturnVolume(1) AXGetMode AXInit AXIsInit AXRegisterAuxACallback(3) AXRegisterCallback(1) AXRmtAdvancePtr AXRmtGetSamples AXSetAuxAReturnVolume(7) AXSetAuxBReturnVolume(3) AXSetAuxCReturnVolume(3) __AXAllocInit(1) __AXAuxInit(1) __AXClInit(1) __AXDSPDoneCallback __AXDSPInitCallback __AXDSPRequestCallback __AXDSPResumeCallback __AXDepopFadeMain __AXDepopFadeRmt __AXDepopVoice __AXGetAuxAInput __AXGetAuxAInputDpl2 __AXGetAuxAOutput __AXGetAuxAOutputDpl2Ls __AXGetAuxAOutputDpl2R __AXGetAuxAOutputDpl2Rs __AXGetAuxBInput __AXGetAuxBInputDpl2 __AXGetAuxBOutput __AXGetAuxBOutputDpl2Ls __AXGetAuxBOutputDpl2R __AXGetAuxBOutputDpl2Rs __AXGetAuxCInput __AXGetAuxCOutput __AXGetCommandListAddress __AXGetCommandListCycles __AXGetNumVoices __AXGetPBs __AXGetStackHead __AXGetStudio __AXNextFrame __AXOutAiCallback __AXOutInit(1) __AXOutInitDSP __AXOutNewFrame __AXPrintStudio __AXProcessAux __AXPushCallbackStack __AXPushFreeStack __AXRemoveFromStack __AXSPBInit(1) __AXServiceCallbackStack __AXServiceVPB __AXSetPBDefault __AXSyncPBs __AXVPBInit(1) __AXVPBInitCommon
AXFX (11 named, 5 with a call site outside the SDK): AXFXChorusInit(3) AXFXGetHooks(1) AXFXReverbHiCallback AXFXReverbHiExpCallback AXFXReverbHiExpInit AXFXReverbHiExpShutdown AXFXReverbHiInit(1) AXFXReverbHiShutdown(2) AXFXSetHooks(3) __AXFXAllocFunction __AXFXFreeFunction

Status: HW-MODELLED. hw.cpp models DSP reset/halt, mailboxes, the micro-code handshake and the AI DMA that paces one 96-sample block per 3 ms; ax.cpp re-implements the Wii AX mixer in C++ (ADPCM/PCM voices, resampler, aux A/B/C, Remote speakers); audio.cpp plays through SDL3. __AIDHandler is hooked to keep the AI interrupt out of a block in progress.
The game has AXRmtGetSamples, AXRmtAdvancePtr (Remote speaker), AXGetAuxC*, __AXOutInitDSP: the 2009-10 Wii AX that wiikit models (PB 0x140 bytes). Not yet checked against this game's parameter blocks. AXFX reverbs and chorus are CPU-side effects through the aux callbacks and run recompiled (5 outside sites).
Risk: medium. No DSP code runs, so any micro-code besides the init code and AX would stall; the symbols show only the standard task API (DSPAddTask, DSPAssertTask, __DSP_boot_task). Without Dolphin's `dsp_coef.bin` in `../fonts` the resampler is linear.

### DVD, ARC (61 named, 22 with a call site outside the SDK)
DVDCancelAsync DVDClose(3) DVDCloseDir(2) DVDConvertPathToEntrynum(1) DVDFastOpen(1) DVDGetCommandBlockStatus DVDGetCurrentDiskID DVDInit(1) DVDInquiryAsync DVDLowClearCoverInterrupt(2) DVDLowClosePartition DVDLowFinalize DVDLowGetControlRegister DVDLowGetCoverRegister(3) DVDLowGetImmBufferReg(1) DVDLowGetNoDiscOpenPartitionParams DVDLowInit DVDLowInquiry DVDLowMaskCoverInterrupt(2) DVDLowOpenPartition DVDLowOpenPartitionWithTmdAndTicketView DVDLowPrepareCoverRegister DVDLowRead DVDLowReadDiskID(1) DVDLowReportKey DVDLowRequestError(2) DVDLowReset(1) DVDLowSeek DVDLowSetMaximumRotation DVDLowSetSpinupFlag(1) DVDLowStopMotor(1) DVDLowUnencryptedRead DVDLowUnmaskStatusInterrupts DVDOpen(2) DVDOpenDir(2) DVDReadAbsAsyncPrio DVDReadAsyncPrio(1) DVDReadDir(2) DVDReadPrio(3) DVDResume DVDSetAutoFatalMessaging(1) DVDSetAutoInvalidation __DVDCheckDevice __DVDCheckWaitingQueue __DVDClearWaitingQueue(1) __DVDDequeueWaitingQueue __DVDFSInit __DVDGetAutoFatalMessaging __DVDGetCoverStatus __DVDGetNextWaitingQueue __DVDLowTestAlarm __DVDPopWaitingQueue __DVDPrepareReset __DVDPrepareResetAsync __DVDPrintFatalMessage __DVDPushWaitingQueue __DVDRestartMotor __DVDShowFatalMessage __DVDStopMotorAsync __DVDStoreErrorCode(8) __DVDTestAlarm
ARC (11 named, 11 with a call site outside the SDK): ARCChangeDir(6) ARCClose(2) ARCCloseDir(1) ARCConvertPathToEntrynum(3) ARCFastOpen(2) ARCGetLength(2) ARCGetStartAddrInMem(5) ARCInitHandle(3) ARCOpen(3) ARCOpenDir(1) ARCReadDir(1)

Status: HW-MODELLED through IOS. DVDLow* issues `/dev/di` ioctls; ios.cpp answers Inquiry (0x12), ReadDiskID (0x70), Read (0x71), UnencryptedRead (0x8D), ReportKey (0xA4, fails as the SDK expects), RequestError (0xE0), cover and status registers, and treats the OpenPartition family (0x86, 0x8E, 0xAB, 0xE3, 0xE4, 0xDB) as success. The FST that boot.cpp places in MEM1 serves DVDOpen, DVDReadPrio, DVDOpenDir, DVDReadDir and DVDConvertPathToEntrynum from the extracted tree. ARC* (11 sites) reads in-memory U8 archives (homebtn*.arc): pure software.
Risk: low. DVDInit, DVDInquiryAsync and __DVDCheckDevice sit on the OSInit path and ios.cpp's comments show that check was handled. The game's `hwFile*`/`hwStream*` layer reaches the disc through DVDReadAsyncPrio (1) and DVDReadPrio (3). Error paths: DVDLowSetSpinupFlag, DVDLowStopMotor, __DVDStoreErrorCode (8).

### IPC, IOS_, ISFS, ESP
IPC (14 named, 0 with a call site outside the SDK): IPCCltInit IPCCltReInit IPCGetBufferHi IPCGetBufferLo IPCInit IPCInterruptHandler IPCReInit IPCReadReg IPCSetBufferLo IPCWriteReg IPCiProfAck IPCiProfInit IPCiProfQueueReq IPCiProfReply
IOS_ (14 named, 0 with a call site outside the SDK): IOS_Close IOS_CloseAsync IOS_Ioctl IOS_IoctlAsync IOS_Ioctlv IOS_IoctlvAsync IOS_Open IOS_OpenAsync IOS_Read IOS_ReadAsync IOS_Seek IOS_SeekAsync IOS_Write IOS_WriteAsync
ISFS_ (24 named, 2 with a call site outside the SDK): ISFS_Close ISFS_CloseAsync ISFS_CreateDir ISFS_CreateDirAsync ISFS_CreateFile ISFS_CreateFileAsync ISFS_Delete ISFS_DeleteAsync ISFS_GetAttr ISFS_GetAttrAsync ISFS_GetFileStats ISFS_GetUsage ISFS_Open ISFS_OpenAsync(1) ISFS_OpenLib ISFS_Read ISFS_ReadAsync ISFS_ReadDir(1) ISFS_ReadDirAsync ISFS_Seek ISFS_SeekAsync ISFS_ShutdownAsync ISFS_Write ISFS_WriteAsync
ESP_ (7 named, 0 with a call site outside the SDK): ESP_CloseLib ESP_DiGetTicketView ESP_DiGetTmd ESP_GetDataDir ESP_GetTitleId ESP_InitLib ESP_LaunchTitle

Status: HW-MODELLED. The whole client runs recompiled over the IPC registers; ios.cpp is the IOS side with these devices: `/dev/di`; `/dev/fs` (ioctl 0x01 Format, 0x02 GetStats, 0x03 and 0x09 Create, 0x05 SetAttr, 0x06 GetAttr, 0x07 Delete, 0x08 Rename, 0x0D Shutdown; ioctlv 0x04 ReadDir, 0x0C GetUsage); NAND files by path (read, write, seek, GetFileStats 0x0B); `/dev/es` (GetDeviceID, title lists, ticket and TMD views, GetTitleDir, GetTitleID, GetConsumption, GetBoot2Version, TMD and size, LaunchTitle); `/dev/stm/immediate`, `/dev/stm/eventhook`; `/dev/usb/hid`. Anything else fails to open and each unknown call is logged.
IOS device strings in the game's DOL: /dev/di, /dev/es, /dev/fs, /dev/stm/eventhook, /dev/net/kd/request, /dev/net/kd/time, /dev/usb/%s/%x/%x (the Bluetooth dongle, WUD), /dev/usb/kbd. The last four are not provided.
Risk: low for boot. GetUsage returns "0 blocks, 1 inode" and GetStats a fixed block, so a save-space check sees an empty NAND.

### NAND, SC
NAND (31 named, 12 with a call site outside the SDK): NANDCheck NANDClose(3) NANDCloseAsync NANDCreate(4) NANDDelete NANDGetCurrentDir(1) NANDGetHomeDir NANDGetLength(1) NANDGetStatus(1) NANDGetUserData(1) NANDInit NANDOpen(3) NANDOpenAsync NANDPrivateCreate NANDPrivateCreateAsync NANDPrivateCreateDirAsync NANDPrivateDelete NANDPrivateDeleteAsync NANDPrivateGetStatus NANDPrivateGetStatusAsync NANDPrivateGetTypeAsync NANDPrivateOpen NANDPrivateOpenAsync NANDRead(3) NANDReadAsync(1) NANDSecretGetUsage NANDSeek(8) NANDSeekAsync(1) NANDSetUserData NANDWrite(20) NANDWriteAsync
SC (28 named, 8 with a call site outside the SDK): SCCheckStatus SCFindByteArrayItem SCFindS8Item SCFindU32Item SCFindU8Item SCFlushAsync(1) SCGetAspectRatio(2) SCGetBtDeviceInfoArray(1) SCGetBtDpdSensibility SCGetCounterBias SCGetDisplayOffsetH SCGetIdleMode SCGetLanguage(1) SCGetProductArea SCGetProductGameRegion SCGetProgressiveMode(1) SCGetScreenSaverMode SCGetSoundMode(1) SCGetWpadSensorBarPosition SCGetWpadSpeakerVolume SCInit(1) SCReloadConfFileAsync SCReplaceByteArrayItem SCReplaceIntegerItem SCReplaceU8Item SCSetBtDeviceInfoArray(1) SCSetWpadSpeakerVolume __SCFlushSyncCallback

Status: HW-MODELLED. The NAND is a host folder (`--nand`, default `EXTRACT_DIR/../nand`); wiikit creates /shared2/sys, /tmp, /sys and `/title/<hi>/<lo>/data` (from the ticket's title id) at start and empties /tmp. SYSCONF is written on first run (items BT.DINF, BT.SENS, BT.BAR, BT.SPKV, BT.MOT, IPL.LNG, IPL.AR, IPL.SND, IPL.PGS, IPL.E60, IPL.SSV, IPL.DH, IPL.CB, IPL.IDL) and serves SCGet*. The game saves through NANDCreate (4 sites), NANDOpen (3), NANDSeek (8), NANDWrite (20), NANDRead (3), NANDReadAsync and NANDSeekAsync (1 each), all mapped to the file ioctls above. SCGetBtDeviceInfoArray and SCSetBtDeviceInfoArray (1 each) read and write BT.DINF, which wiikit holds.
Gaps: wiikit does not create `/title/00000001/00000002/data/` or its files, which the SDK touches during OSInit: `setting.txt` (SCInit: region/area), `state.dat` (__OSReadStateFlags, __OSWriteStateFlags), `play_rec.dat` (__OSStartPlayRecord). Also strings for `/shared2/sys/NANDBOOTINFO`, `/shared2/test2/nanderr.log`, `/shared2/test2/dvderror.dat`, `/shared2/expired`, `/tmp/parts.dat`. Sibling ports on the same SDK family booted without them, so ENOENT is probably tolerated, but pre-seeding is cheap.
Save path: `<nand>/title/<hi>/<lo>/data/...` (strings `/title/%08x/%08x/data` and `/title/%08x/%08x/content`). Profile and settings code (`bpCallbackProfile*`, `bfingameMenuSave*SetupCallback`) is the writer. Risk: low.

### WPAD, KPAD, WUD, BTA, BTE
WPAD (47 named, 19 with a call site outside the SDK): WPADCanSendStreamData* WPADControlDpd* WPADControlLed(1) WPADControlMotor*(1) WPADControlSpeaker*(3) WPADDisconnect*(1) WPADEnableMotor*(2) WPADGetAccGravityUnit* WPADGetDataFormat* WPADGetDpdSensitivity* WPADGetInfoAsync*(1) WPADGetSensorBarPosition*(1) WPADGetSpeakerVolume*(1) WPADGetStatus* WPADGetWorkMemorySize(1) WPADInit* WPADIsDpdEnabled* WPADIsMotorEnabled*(2) WPADIsSpeakerEnabled*(2) WPADProbe*(4) WPADRead* WPADRegisterAllocator*(3) WPADSaveConfig*(1) WPADSendStreamData* WPADSetAutoSamplingBuf* WPADSetClearDeviceCallback(4) WPADSetConnectCallback*(2) WPADSetExtensionCallback*(2) WPADSetSamplingCallback* WPADSetSimpleSyncCallback*(2) WPADSetSpeakerVolume*(2) WPADiCheckContInputs WPADiClearQueue WPADiCopyOut WPADiCreateKey WPADiCreateKeyFor3rd WPADiDecode WPADiExcludeButton WPADiHIDParser WPADiManageHandler0 WPADiRadioSensitivity WPADiRecvCallback WPADiRetrieveChannel WPADiSendData WPADiSendReadData WPADiSendWriteData WPADiSendWriteDataCmd
KPAD (6 named, 4 with a call site outside the SDK): KPADInit*(1) KPADRead*(1) KPADSetAccParam*(1) KPADSetSensorHeight(2) KPADiControlDpdCallback KPADiSamplingCallback
WUD (26 named, 2 with a call site outside the SDK): WUDDeviceStatusCallback WUDGetBufferStatus WUDGetStatus WUDInit WUDRegisterAllocator WUDSecurityCallback WUDSetClearDeviceCallback WUDSetDisableChannel WUDSetHidConnCallback WUDSetHidRecvCallback WUDSetSniffMode WUDSetVisibility WUDStopSyncSimple WUDStoredLinkKeyCallback WUDiClearUnregisteredDevice WUDiDeleteDevice WUDiGetDevInfo WUDiGetNewDevInfo(2) WUDiMoveBottomSmpDevInfoPtr WUDiMoveBottomStdDevInfoPtr WUDiMoveTopOfDisconnectedSmpDevice WUDiMoveTopOfDisconnectedStdDevice WUDiMoveTopSmpDevInfoPtr(1) WUDiMoveTopStdDevInfoPtr WUDiSaveDeviceToNand WUDiTerminateDevice
BTA/BTE: BTA_CleanUp BTA_DisableBluetooth BTA_DmAddDevice BTA_DmIsDeviceUp BTA_DmPinReply BTA_DmRemoveDevice BTA_DmSearch BTA_DmSearchCancel(1) BTA_DmSendHciReset BTA_DmSetDeviceName BTA_DmSetVisibility BTA_EnableBluetooth BTA_HhAddDev BTA_HhClose BTA_HhDisable BTA_HhEnable BTA_HhGetAclQueueInfo BTA_HhOpen BTA_HhRemoveDev BTA_HhSendData BTA_Init BTE_Init BTE_InitStack(1)

Status: HOOKED at the public API (wpad.cpp). The Bluetooth stack never starts: WPADInit is replaced, so WUDInit and BTE_Init are bypassed. Channel 0 is driven by mouse and keyboard; channels 1-3 are empty. WPADGetStatus returns SETUP.
Game functions NOT covered by any hook:
- WPADControlLed: 2 sites (1 outside the SDK). It would run the recompiled WPAD command queue (WPADiSendData) on a control block WPADInit never set up. MISSING.
- WPADSetClearDeviceCallback: 6 sites (4 outside the SDK, probably the homebutton code). MISSING.
- KPADSetSensorHeight: 2 outside sites. wiikit hooks the Get form, which this game lacks. MISSING.
- SDK-internal and reachable only through unhooked entries: WPADiClearQueue (4), WPADiSendData (2), WPADiSendReadData (4), WPADiSendWriteData (6), WPADiSendWriteDataCmd (6), WPADiDecode (6), WPADiRetrieveChannel, WPADGetWorkMemorySize, WUDGetStatus (2), WUDSetVisibility (2), WUDSetHidRecvCallback (4).
- KPADiSamplingCallback and KPADiControlDpdCallback are registered by KPADInit's real body; with KPADInit hooked they never run, so the hook must fill KPADStatus itself.
KPADStatus size: wiikit defaults to 0xF0 and has `wpad_set_kpad_status_size()` (wpad.cpp:369) because older SDKs use 0x84 or 0xB0. This game's size was not determined here; it is visible from the one KPADRead call site. The port must also say whether the game uses the Nunchuk or Classic (`wpad_set_nunchuk`, `wpad_set_classic`).
Risk: HIGH for controls, none for boot.

### PAD, SI
PAD (13 named, 3 with a call site outside the SDK): PADInit(1) PADOriginCallback PADOriginUpdateCallback PADProbeCallback PADRead(1) PADRecalibrate PADReceiveCheckCallback PADReset(1) PADTypeAndStatusCallback PAD_OnReset PAD_SamplingHandler PAD_UpdateOrigin __PADDisableRecalibration
SI (7 named, 0 with a call site outside the SDK): SIGetType SIInit SIInterruptHandler SISetSamplingRate SISetXY SITransfer __SITransfer

Status: HW-MODELLED as "no controller": on the Wii hw.cpp makes every SI transfer time out, so PADInit, PADReset and PADRead (1, 3, 1 outside sites) report nothing connected. Risk: low.

### EXI, DB
EXI (16 named, 0 with a call site outside the SDK): EXIAttach EXIDeselect EXIDetach EXIDma EXIGetID EXIImm EXIImmEx EXIInit EXIIntrruptHandler EXILock EXISelect EXISetExiCallback EXISync EXIUnlock __EXI2Imm __EXIProbe
DB (19 named, 1 with a call site outside the SDK): DBClose DBInit(1) DBInitComm DBInitInterrupts DBOpen DBPrintf DBQueryData DBRead DBWrite __DBEXIInit __DBEXIReadRam __DBEXIReadReg __DBEXIWriteRam __DBEXIWriteReg __DBExceptionDestination __DBExceptionDestinationAux __DBIntrHandler __DBIsExceptionMarked __DBMtrHandler

Status: HW-MODELLED. hw.cpp has three EXI channels; channel 0 device 1 is the IPL chip with RTC, SRAM (for __OSInitSram, __OSReadROM), UART and boot ROM fonts (OSLoadFont and OSGetFontTexel need `font_western.bin` and `font_japanese.bin` in `../fonts`; Dolphin's free fonts work). DBInit (1 outside site) attaches to EXI2: nothing answers, so DB is inert. Risk: low.

### MEM, LC, DC, IC, PPC, PSMTX
MEM (16 named, 6 with a call site outside the SDK): MEMAllocFromAllocator(24) MEMAllocFromExpHeapEx(2) MEMAppendListObject MEMCreateExpHeapEx(1) MEMDestroyExpHeap MEMFreeToAllocator(27) MEMFreeToExpHeap MEMGetNextListObject MEMInitAllocatorForExpHeap(1) MEMInitList MEMIntrruptHandler MEMRemoveListObject MEM_ExpAllocNewBlock(2) MEM_FreeForUnitHeap MEMiFinalizeHeap MEMiInitHeapHead
LC: LCDisable LCEnable(1) LCLoadBlocks(3) LCQueueWait(12) LCStoreBlocks(4) LCStoreData(2) __LCEnable
DC: DCEnable DCFlushRange(14) DCFlushRangeNoSync DCInvalidateRange(1) DCStoreRange(22) DCZeroRange(2)
IC: ICEnable ICFlashInvalidate ICInvalidateRange
PPC: PPCDisableSpeculation PPCHalt* PPCMffpscr PPCMfhid0 PPCMfhid2 PPCMfl2cr PPCMfmsr PPCMtdec PPCMtfpscr PPCMthid0 PPCMthid2 PPCMthid4 PPCMtl2cr PPCMtmmcr0 PPCMtmmcr1 PPCMtmsr PPCMtpmc1 PPCMtpmc2 PPCMtpmc3 PPCMtpmc4 PPCMtwpar PPCSetFpNonIEEEMode PPCSync(6)
PSMTX/PSVEC/C_MTX: PSMTXConcat(7) PSMTXCopy(2) PSMTXIdentity(3) PSMTXInverse(1) PSMTXRotRad(3) PSMTXScale(1) PSMTXTrans(2) PSMTXTransApply(1) __PSMTXRotAxisRadInternal PSVECCrossProduct(1) PSVECDotProduct(5) PSVECMag(1) PSVECNormalize(4) C_MTXOrtho(2) C_MTXPerspective(1)

Status: heaps (expheap and allocator) are pure software. MEMIntrruptHandler serves the memory-protection interrupt, whose registers read back. The locked cache is a real 16 KiB region at 0xE0000000 (mem.cpp) and its DMA (LCLoadBlocks, LCStoreBlocks, LCQueueWait; 5 outside sites) is handled by hw.cpp, as the README says for The Last Story and Conduit 2. DC and IC are no-ops on the host. Paired-single math is a recompiler concern (ppc.h, recomp/emit.py). Risk: low.

### NWC24
NWC24 (6 named, 0 with a call site outside the SDK): NWC24Shutdown_ NWC24SuspendScheduler NWC24iPrepareShutdown NWC24iRequestShutdown NWC24iSetRtcCounter_ NWC24iSynchronizeRtcCounter

Only __OSInitNet (NWC24iPrepareShutdown, NWC24SuspendScheduler, NWC24iSynchronizeRtcCounter) and the shutdown path call these. They open `/dev/net/kd/request` and `/dev/net/kd/time` through IOS_Open; wiikit has no such device, so the open fails and the SDK should carry on. Risk: low; read the boot log for the OSReport lines __OSInitNet prints on failure.

### SO, NHTTP, NCD, KD, SSL, WD
No such symbol exists. See section 4.

## 4. Game-specific needs

Network
- The prototype carries game-level online code: CLobbyMgr (99 symbols), FRDNetPeer (61), CNetMgr, CNetGameMgr, CNetGameMgrBF, CNetworkComponent, GUI_Menu_GameSpy_Login_Page, `netInit` (0x80353624), `netSetDedicatedServer` (0x80415688), `networkJoinGameBFByIPAddr` (0x800DCAB8), and script-name strings `connectGamespy`, `createGamespyAccount`, `disconnectGamespy`, `BF3DediLANSvr`, `LobbyErrorIPAddressNotDetected`, `LobbyErrorPrimaryDNSIPAddressNotDetected`.
- There is no SO*/socket/NHTTP/NCD symbol and no `/dev/net/ip/*` or `/dev/net/ncd/*` string in the DOL; the only net device strings are `/dev/net/kd/request` and `/dev/net/kd/time` (NWC24). So the transport is either unnamed code or absent (a stubbed lobby). Which one is not verified without disassembling netInit. The `gsi*CriticalSection` symbols are used by physics and AI code: engine wrappers, not a GameSpy SDK.
- wiikit has no `/dev/net/*` device (nothing in runtime/). A LAN port would add `/dev/net/ip/top` (socket, bind, sendto, recvfrom, setsockopt, getaddrinfo ioctlv) in ios.cpp mapped to host UDP; the PC port's LAN uses UDP 30000 and 60004 (swbf3-revival/docs/static_analysis_v0.4.2.md). Not needed for the title screen.

NAND saves
- Under `<nand>/title/<hi>/<lo>/data/`, see the NAND section. The title id comes from `ticket.bin` in the extract folder; ios_init stops with an error if ticket.bin or tmd.bin is missing.

MEM2 above 64 MB
- wiikit's MEM2 is fixed at 64 MiB: `kRegions` in runtime/mem.cpp (0x04000000 at 0x90000000) and the low-memory globals in boot.cpp (0x80003118 and 0x8000311C sizes, 0x80003120 end 0x93600000, arena 0x90000800 to 0x935E0000, IPC buffer 0x935E0000). The game reads the arena through OSGetMEM2ArenaHi (8 sites), OSGetMEM2ArenaLo (12), OSSetMEM2ArenaLo and OSSetMEM2ArenaHi (1 each) and builds heaps with MEMCreateExpHeapEx (2 sites), so it is bounded by those globals.
- The 256 MB expansion belongs to the PC port (identity map at 0x90000000, mirrors at 0x1_00000000; swbf3-revival/research/runtime_memory.md). The Wii binary was built for 64 MB and should not need more. Recommendation: keep 64 MB for boot. If later needed, change kRegions and the six low-memory values together and keep the IPC buffer inside the end.

Threads
- OSCreateThread has 4 direct call sites, in unnamed code near terrain/NAND code, the OS PlayTime alarm handler (__OSPlayTimeAlarmExpired), an OS wrapper (os::calls_OSSuspendThread_OSCreateThread) and the home-menu sound code. Also OSResumeThread (7 sites), OSSleepThread (1), OSInitMutex (4), OSLockMutex (10), OSInitMessageQueue, OSSendMessage and OSReceiveMessage (1 each). Few threads, so the host-thread scheduler (os.cpp) is enough. Threads started through function pointers are not counted. wiikit sets host thread stacks to 64 MiB on POSIX and a 64 KiB reserve flag on Windows (os.cpp:38, 154): check the Windows value against guest stack sizes if a thread dies.
- GXCPInterruptHandler calls OSResumeThread (the GX FIFO-overflow thread wake), so the CP interrupt path must keep working.

Alarms
- OSCreateAlarm 39 sites, OSSetAlarm 25, OSSetPeriodicAlarm 20, OSCancelAlarm (14 outside sites), OSGetAlarmUserData and OSSetAlarmUserData. Heavy use (game timers plus DVD, AX and VI internals). They run on the decrementer: hw.cpp provides ppc_mtdec and ppc_mfdec and a clock thread. Check timing accuracy at the 3 ms AX frame.

Keyboard
- `/dev/usb/kbd` is a string in the DOL; wiikit offers `/dev/usb/hid` v4 only. The open fails; the game should boot without a keyboard.

## 5. Risk summary

| Area | wiikit status | Boot risk |
|---|---|---|
| OS, threads, alarms, interrupts | HW-MODELLED, 3 hooks | low |
| GX, VI | HW-MODELLED | low (rendering fidelity medium) |
| AX, AI, DSP | HW-MODELLED, AX in C++ | medium (first audio, coef file) |
| DVD, IPC, IOS_, ES | HW-MODELLED | low |
| NAND, ISFS, SC | HW-MODELLED, title data dir not seeded | low to medium |
| WPAD, KPAD | HOOKED, 3 game functions uncovered, struct size unknown | high for input, none for boot |
| PAD, SI | HW-MODELLED as no controller | low |
| EXI, DB | HW-MODELLED | low |
| NWC24, net, /dev/net/kd | MISSING, fails gracefully | low |
| Sockets, LAN | MISSING | none for boot |
| MEM2 size | 64 MB fixed | none unless assets need more |

## 6. Prioritized gap list: boot to the title screen

1. Disc inputs. wiiboot needs an `EXTRACT_DIR` with sys/boot.bin, sys/bi2.bin, sys/fst.bin, sys/main.dol, tmd.bin, ticket.bin and ideally disc/region.bin (boot.cpp; ios_init dies without ticket and TMD). Only `SWBF3_work/recomp/main.dol` was found here. Without a disc image these files must be synthesised (title id, FST for the data tree the game reads).
2. KPADStatus size for this SDK: call `wpad_set_kpad_status_size()` with the size the game's KPADRead call site expects, and choose Remote only or Classic/Nunchuk. Otherwise the hook writes 0xF0 bytes into a differently sized array.
3. Hook the three uncovered game functions (WPADControlLed, WPADSetClearDeviceCallback, KPADSetSensorHeight). Cheapest: add the names to hooks.txt and bind them to the existing no-op loop in wpad.cpp (near line 383); WPADSetClearDeviceCallback may need to store the callback.
4. Pre-seed the NAND: `/title/00000001/00000002/data/` with `setting.txt`, `state.dat`, `play_rec.dat`, plus `/shared2/test2` and `/shared2/sys/NANDBOOTINFO`. Confirm in the first `--mmio-log` run that SCInit, __OSReadStateFlags and __OSStartPlayRecord proceed.
5. Put `font_western.bin`, `font_japanese.bin` and `dsp_coef.bin` in `../fonts` (OSLoadFont and the resampler).
6. Read the boot log for the expected IOS open failures: `/dev/net/kd/request`, `/dev/net/kd/time`, `/dev/usb/kbd`. The dongle path `/dev/usb/%s/%x/%x` must never be opened; if it is, a WPAD or WUD path escaped the hooks.
7. Verify the AX parameter-block layout against the game's first AXSetVoice* stores before judging silence (PB 0x140 bytes assumed).
8. If the save manager refuses for "no space", make `/dev/fs` GetUsage and GetStats report free blocks from the host folder.
9. Later, not for boot: `/dev/net/ip/top` for LAN, MEM2 growth, a GameCube pad on SI.

## 7. Not checked
- No disassembly: indirect call targets, how the network layer sends packets, the KPADStatus size and the AX PB layout are inferred or open.
- An SO* name missing from the symbol table is evidence, not proof, that no socket code exists.
- Call counts come from a build tree still changing during this study (report.txt shows 3 gaps and 1,637 unsupported words while recomp_run1.log shows 0 gaps and 76).

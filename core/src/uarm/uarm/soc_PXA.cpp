#include "mmiodev_MemoryStickController.h"
#include "CPU.h"
#include "icache.h"
// clang-format off
#include "soc_generic_impl.h" // IWYU pragma: keep
// clang-format on

#include "soc_PXA.h"
#include "xscale_cost.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "CPU.h"
#include "MMU.h"
#include "RAM.h"
#include "ROM.h"
#include "cputil.h"
#include "device.h"
#include "device_configuration.h"
#include "keys.h"
#include "net/WifiRouter.h"
#include "pace_patch.h"
#include "patch68k.h"
#include "patch_dispatch.h"
#include "patches.h"
#include "peephole.h"
#include "pxa255_DSP.h"
#include "pxa255_UDC.h"
#include "pxa270_IMC.h"
#include "pxa270_KPC.h"
#include "pxa270_OHCI.h"
#include "pxa270_UDC.h"
#include "pxa270_WMMX.h"
#include "pxa_AC97.h"
#include "pxa_DMA.h"
#include "pxa_GPIO.h"
#include "pxa_I2C.h"
#include "pxa_I2S.h"
#include "pxa_IC.h"
#include "pxa_LCD.h"
#include "pxa_MMC.h"
#include "pxa_MemCtrl.h"
#include "pxa_PWM.h"
#include "pxa_PwrClk.h"
#include "spitz_nand.h"
#include "spitz_pcmcia.h"
#include "pxa_RTC.h"
#include "pxa_SSP.h"
#include "pxa_TIMR.h"
#include "pxa_UART.h"
#include "reschedule.h"
#include "rom_info5.h"
#include "syscall_dispatch.h"
#include "deviceSonyTG50.h"
#include "md5.h"
#include "sync/Sha256.h"
#include "audio_queue.h"
#include "PalmSdioWifi.h"

#define SAVESTATE_VERSION 2

#define CPUID_PXA250 0x69052902ul
#define CPUID_PXA255 0x69052D06ul  // spepping A0
#define CPUID_PXA260 0x69052D06ul  // spepping B1
#define CPUID_PXA270 0x69054114ul  // stepping C0

#define SRAM_BASE 0x5c000000ul
#define SRAM_SIZE 0x00040000ul

#define ROM_BASE 0x00000000UL
#define RAM_BASE 0xA0000000UL

#define PXA_I2C_BASE 0x40301680UL
#define PXA_PWR_I2C_BASE 0x40F00180UL

#define PCM_HZ_ENABLED 44300
#define PCM_HZ_DISABLED (44100 / 3)

SocPXA::SocPXA(enum DeviceType5 deviceType, uint32_t ramSize, void *romData, const uint32_t romSize,
               uint8_t *nandContent, size_t nandSize, int gdbPort, uint_fast8_t socRev,
               bool deferSpitzBoot, bool spitzFactoryReset) {
    RomInfo5 romInfo(romData, romSize);
    const auto* variant = romInfo.GetFirmwareVariant();
    disableSleep = variant && variant->deviceType == deviceType && variant->disableSleep;

    struct Reschedule rescheduleCb = {.rescheduleCb = RescheduleCB, .ctx = this};
    struct GetEmuTime getEmuTime = {.getTimeF = GetTimeCB, .userdata = this};

    const bool spitz = deviceTypeIsZaurus5(deviceType);
    const bool zire31 = deviceType == deviceTypeZire31;
    if (spitz) socRev = 2;
    this->socRev = socRev;

    if (ramSize == 0) ramSize = spitz ? 64 << 20 : 16 << 20;
    if (!deviceConfigurationSupportsRamSize(deviceType, ramSize))
        ERR("unsupported RAM size %u\n", ramSize);

    this->ramSize = ramSize;
    // TG50 has 16 MiB fitted; uARM uses 17 MiB of backing for its RAM probe.
    ramBackingSize = deviceType == deviceTypeTG50 ? tg50RamBackingSize : ramSize;
    const auto* profile = deviceProfile5(deviceType);
    checkpointFence = profile && profile->capabilities.microphone;
    backgroundPanel = profile && profile->capabilities.backgroundPanel;
    this->ramBase = RAM_BASE;

    AllocateBuffers();
    SetupScheduler();

    cpu = cpuInit(ROM_BASE, mem, ARM_MEMORY_SYSTEM_MMU, true /* xscale */, false /* omap */,
                  gdbPort, deviceType == deviceTypeTG50 ? CPUID_PXA250
                      : socRev ? ((socRev == 1) ? CPUID_PXA260 : CPUID_PXA270) : CPUID_PXA255,
                  socRev == 2 ? 0x0B1AA1AAUL : 0x0B16A16AUL, patchDispatch, pacePatch, systemState);

    if (spitz && gdbPort < 0) cpuSetAbortLogLimit(cpu, true);
#if defined(__ANDROID__) && defined(__aarch64__)
    if (deviceType == DeviceType5::deviceTypeTX && socRev == 2 && gdbPort < 0)
        cpuSetAbortLogLimit(cpu, true);
#endif

    // XScale cost model: the table, region and data cache charges; PwrClk sets the clocks.
    cpuSetCostModel(cpu, true, uint8_t(socRev == 2 ? cost::Core::pxa27x : cost::Core::pxa25x), true);

    cpuSetDebugSoc(cpu,this);
    if (!spitz) cpuSetM68kSyscallHandler(cpu, NetworkSimulation::Dispatch, &networkSimulation);
    patchDispatchSetCpu(patchDispatch, cpu);

    syscallDispatch = initSyscallDispatch(this);
    // TX boots through IPL/NAND. E2 ROM patches are not validated for this layout.
    // Retail E2 keeps SysSleep and auto-off. Firmware with Power disabled uses
    // the inherited no-sleep patch, as does the patched FrankenE2 ROM.
    // Both Zire ROMs boot directly from NOR.
    if (!spitz && !zire31 && deviceType != deviceTypeTG50 && deviceType != deviceTypeTX && deviceType != deviceTypeZire72)
        patchContext = registerPatches(patchDispatch, syscallDispatch, cpu, systemState,
            deviceType == DeviceType5::deviceTypeE2 && !disableSleep ? PATCH_FEATURE_ALL & ~PATCH_FEATURE_NO_SLEEP
                                                     : PATCH_FEATURE_ALL);

    ram = ramInit(mem, this, RAM_BASE, ramBackingSize, &bufferMemory, true);
    if (deviceType == deviceTypeFrankenE2 && romSize == 0x800000) {
        constexpr size_t loopbackExportCount = 0x5178e0;
        const auto* bytes = static_cast<const uint8_t*>(romData);
        const auto digest = frondSync::Sha256Hex(bytes, romSize);
        if (digest == "e3b8f76070f9e58942aa5b6d730c2b9fb3f3ba670dcee292aaac894305fd62ee") {
            // Loopback NetIF uses only exports present in the E3's 68-entry Net Library.
            e3WifiRom.assign(bytes, bytes + romSize);
            e3WifiRom[loopbackExportCount] = 0x44;
            romData = e3WifiRom.data();
            e3WifiCompatible = true;
        } else {
            e3WifiCompatible = digest == "e89a61e98807e5b1a2a61df4f761520b3cb93a2e13a55330833d637a50aefefa";
        }
    }
    rom = romInit(mem, ROM_BASE, romData, romSize, true);
    if (spitz) {
        // Sharp writes to CS0 before entering power sleep. The boot flash is read-only.
        romSetProtectedFlash(rom);
        if (!memRegionAdd(mem, 0x00800000, 0x03800000,
                [](void* context, uint32_t address, uint_fast8_t size, bool write, void* data) {
                    // Stock software reads the 8 MiB chip through higher CS0 addresses.
                    return memAccess(static_cast<ArmMem*>(context), address & 0x007fffff, size, write, data);
                }, mem)) {
            ERR("cannot map the Spitz CS0 alias");
        }
    } else if (zire31) {
        // The 4 MiB flash repeats in the 32 MiB NOR window. Sleep checks its contents at 6 MiB.
        constexpr uint32_t chipSize = 4u << 20;
        constexpr uint32_t norWindow = 32u << 20;
        if (!memRegionAdd(mem, romSize, norWindow - romSize,
                [](void* context, uint32_t address, uint_fast8_t size, bool write, void* data) {
                    auto* flash = static_cast<ArmRom*>(context);
                    const auto offset = address & (chipSize - 1);
                    const auto sizeInDump = romGetSize(flash);
                    if (offset < sizeInDump)
                        return size <= sizeInDump - offset && romAccessF(flash, offset, size, write, data);
                    if (write) return false;
                    // The dump ends at the last Palm card. The rest of the chip reads erased.
                    std::memset(data, 0xff, size);
                    return true;
                }, rom)) {
            ERR("cannot map the Zire 31 CS0 alias");
        }
    }


    void *peepholeBuffer = romGetPeepholeBuffer(rom);

    if (!spitz && !zire31 && deviceType != deviceTypeTG50 && deviceType != deviceTypeTX && deviceType != deviceTypeZire72) {
        pacePatchInit(pacePatch, ROM_BASE, peepholeBuffer, romSize);
        peepholeOptimize((uint32_t *)peepholeBuffer, romSize);
    }
    // The Zires' 5.2.8 PACE uses the standard entry. The NOR mirror carries the native bridge.
    if (zire31 || deviceType == deviceTypeZire72) pacePatchInit(pacePatch, ROM_BASE, peepholeBuffer, romSize);
    if (deviceType == deviceTypeTG50)
        pacePatchInitTg50(pacePatch, ROM_BASE, romGetData(rom), peepholeBuffer, romSize);
    patch68kInit(!spitz && deviceType != deviceTypeTG50 && deviceType != DeviceType5::deviceTypeTX && romInfo.NeedsNandPatch()
                     ? PATCH_68K_NVFS : 0);

    vSD = vsdInit(sdCardRead, sdCardWrite, 0, spitz);

    switch (spitz ? RamTerminationNone : deviceGetRamTerminationStyle()) {
        case RamTerminationMirror:

            // ram mirror for ram probe code
            ramMirror = ramInit(mem, this, RAM_BASE + ramBackingSize, ramBackingSize, &bufferMemory, false);
            break;

        case RamTerminationWriteIgnore:
            ERR("termination not supported");
            break;

        case RamTerminationNone:
            break;

        default:
            __builtin_unreachable();
            break;
    }

    ic = pxaIcInit(cpu, mem, this, socRev);
    dma = pxaDmaInit(mem, rescheduleCb, ic);

    if (socRev == 0 || socRev == 1) {
        dsp = pxa255dspInit(cpu);
    } else if (socRev == 2) {
        wmmx = pxa270wmmxInit(cpu);
        imc = pxaImcInit(mem);
        kpc = pxaKpcInit(mem, ic);
        sram = ramInit(mem, this, SRAM_BASE, SRAM_SIZE, &bufferSram, false);
        sramFb = sram;
        sramBase = SRAM_BASE;
        sramSize = SRAM_SIZE;
    }

    gpio = pxaGpioInit(mem, ic, socRev);
    tmr = pxaTimrInit(mem, ic);
    // The OS timer runs in batches up to its next match, synchronised on register access,
    // so the CPU runs longer stretches between scheduler updates. Every PXA device does this.
    pxaTimrEnableBatching(tmr, TimerElapsedCB, TimerRescheduleCB, this);
    cpuSetDelayTimer(cpu, kPxaTimrOscrPa, OscrPeekCB, this, zire31);
    // GPIO levels change only at scheduler events, for the Fast poll skip.
    cpuSetPollPeek(cpu, GpioPeekCB, this);
    rtc = pxaRtcInit(mem, ic, spitz);
    ffUart = pxaUartInit(mem, rescheduleCb, ic, PXA_FFUART_BASE, PXA_I_FFUART, socRev == 2);
    stUart = pxaUartInit(mem, rescheduleCb, ic, PXA_STUART_BASE, PXA_I_STUART, socRev == 2);
    btUart = pxaUartInit(mem, rescheduleCb, ic, PXA_BTUART_BASE, PXA_I_BTUART, socRev == 2);

    if (socRev != 2) {
        hwUart = pxaUartInit(mem, rescheduleCb, ic, PXA_HWUART_BASE, PXA_I_HWUART, true);
    }

    if (socRev == 2) {
        // DRCMR request lines: RX, then TX at the next number (PXA27x table 5-13).
        const std::pair<PxaUart*, uint8_t> lines[] = {
            {ffUart, DMA_CMR_FFUART_RX}, {btUart, DMA_CMR_BTUART_RX}, {stUart, DMA_CMR_STUART_RX}};
        for (size_t i = 0; i < 3; i++) {
            uartDma[i] = {dma, lines[i].second};
            pxaUartSetDma(lines[i].first, [](void* context, bool receive, bool requested) {
                auto* line = static_cast<UartDmaLine*>(context);
                pxaDmaExternalReq(line->dma, line->rxRequest + (receive ? 0 : 1), requested);
            }, &uartDma[i]);
            const PxaDmaPeripheral handshake{
                [](void* uart) -> uint_fast8_t { return pxaUartDmaValidBytes(static_cast<PxaUart*>(uart)); },
                [](void* uart) { return pxaUartDmaEndOfReceive(static_cast<PxaUart*>(uart)); },
                [](void* uart) { pxaUartDmaEndOfChain(static_cast<PxaUart*>(uart)); }, lines[i].first};
            pxaDmaSetPeripheral(dma, lines[i].second, &handshake);
            pxaDmaSetPeripheral(dma, lines[i].second + 1, &handshake);
        }
    }

    pwrClk = pxaPwrClkInit(cpu, mem, this, socRev == 2);

    if (socRev == 2) {
        pwrI2c = pxaI2cInit(mem, ic, dma, PXA_PWR_I2C_BASE, PXA_I_PWR_I2C);
        if (spitz && !pxaI2cDeviceAdd(pwrI2c, [](void* context, ActionI2C action, uint_fast8_t byte) -> uint_fast8_t {
                auto& soc = *static_cast<SocPXA*>(context);
                switch (action) {
                    case i2cStart:
                    case i2cRestart:
                        soc.spitzRegulatorPhase = 1;
                        break;
                    case i2cStop:
                        soc.spitzRegulatorPhase = 0;
                        break;
                    case i2cTx:
                        if (soc.spitzRegulatorPhase == 1) {
                            // The ISL6271A takes a write to address 0x0c.
                            soc.spitzRegulatorPhase = byte == 0x18 ? 2 : 0;
                            return soc.spitzRegulatorPhase == 2;
                        }
                        if (soc.spitzRegulatorPhase == 2) {
                            soc.spitzRegulatorVoltage = byte;
                            return 1;
                        }
                        break;
                    case i2cRx:
                        break;
                }
                return 0;
            }, this)) {
            ERR("cannot attach the Spitz core regulator");
        }
    }

    i2c = pxaI2cInit(mem, ic, dma, PXA_I2C_BASE, PXA_I_I2C);
    memCtrl = pxaMemCtrlrInit(mem, cpu, socRev);
    ac97 = pxaAC97Init(mem, ic, dma);

    // SSP/SSP1
    ssp[0] = pxaSspInit(mem, rescheduleCb, ic, dma, PXA_SSP1_BASE, PXA_I_SSP, DMA_CMR_SSP_RX);

    if (socRev == 0 || socRev == 1) {
        // NSSP
        ssp[1] = pxaSspInit(mem, rescheduleCb, ic, dma, PXA_NSSP_BASE, PXA_I_NSSP, DMA_CMR_NSSP_RX);
        udc1 = pxa255UdcInit(mem, ic, dma);
        pxaPwrClkConnectUdc(pwrClk, udc1);
    }

    if (socRev == 1) {
        // ASSP
        ssp[2] = pxaSspInit(mem, rescheduleCb, ic, dma, PXA_ASSP_BASE, PXA_I_ASSP, DMA_CMR_ASSP_RX);
    }

    if (socRev == 2) {
        // SSP2
        ssp[1] = pxaSspInit(mem, rescheduleCb, ic, dma, PXA_SSP2_BASE, PXA_I_SSP2, DMA_CMR_SSP2_RX);

        // SSP3
        ssp[2] = pxaSspInit(mem, rescheduleCb, ic, dma, PXA_SSP3_BASE, PXA_I_SSP3, DMA_CMR_SSP3_RX);

        udc2 = pxa270UdcInit(mem, ic, dma);
    }

    i2s = pxaI2sInit(mem, ic, dma);
    pxaPwrClkConnectI2s(pwrClk, i2s);

    pwm[0] = pxaPwmInit(mem, PXA_PWM0_BASE);
    pwm[1] = pxaPwmInit(mem, PXA_PWM1_BASE);

    if (socRev == 2) {
        pwm[2] = pxaPwmInit(mem, PXA_PWM2_BASE);
        pwm[3] = pxaPwmInit(mem, PXA_PWM3_BASE);
    }

    mmc = pxaMmcInit(mem, ic, dma, socRev == 2);
    if (deviceProfileIsE2Board5(deviceType)) {
        // The slot driver re-arms the active-low GPIO40 interrupt by toggling CCCR master enable.
        pxaMmcSetSdioIrq(mmc, [](void* context, bool asserted) {
            pxaGpioSetState(static_cast<PxaGpio*>(context), 40, !asserted);
        }, gpio);
    }

    displayConfiguration =
        deviceConfigurationDisplayConfigForDevice(deviceType, deviceConfigurationDefaultDisplayMode(deviceType));

    lcd = pxaLcdInit(mem, this, ic, &bufferLcd, displayConfiguration.width,
                     displayConfiguration.height, socRev == 2, spitz);

    kp = keypadInit(gpio, !spitz);

    struct SocPeriphs sp = {};
    sp.mem = mem;
    sp.soc = this;
    sp.gpio = gpio;
    sp.ic = ic;
    sp.dma = dma;
    sp.i2c = i2c;
    sp.i2s = i2s;
    sp.pwm0 = pwm[0];
    sp.pwrClk = pwrClk;
    sp.ac97 = ac97;
    sp.ssp = ssp[0];
    sp.ssp2 = ssp[1];
    sp.ssp3 = ssp[2];
    if (socRev == 2) sp.kpc = kpc;
    irUart = deviceType == deviceTypeTG50 ? ffUart : stUart;
    // The E2's FFUART is its serial port (the T|X's runs paced as a PXA27x); a host endpoint needs the paced model.
    if (deviceProfileIsE2Board5(deviceType)) pxaUartSetPacing(ffUart, true);
    if (profile && profile->capabilities.infrared) {
        pxaUartSetPacing(irUart,true);
        pxaUartSetModeObserver(irUart,RefreshIrConfiguration,this);
        pxaGpioSetConfigurationObserver(gpio,RefreshIrConfiguration,this);
        pxaUartSetFuncs(irUart,
            [](void* ctx) -> uint_fast16_t {
                auto* soc=static_cast<SocPXA*>(ctx);
                if (soc->serialHostHooks.read && soc->SerialEnabled()) return soc->serialHostHooks.read(soc->serialHostHooks.context);
                if (!pxaUartIrReceiveEnabled(soc->irUart) ||
                    (soc->GetDeviceType()==deviceTypeTG50 && !soc->IrPowerEnabled())) return UART_CHAR_NONE;
                if (soc->irHostHooks.read) return soc->IrPowerEnabled() ? soc->irHostHooks.read(soc->irHostHooks.context) : UART_CHAR_NONE;
                return soc->irKeyboard.Read(soc->GetTime());
            }, [](uint_fast16_t value,void* ctx) {
                auto* soc=static_cast<SocPXA*>(ctx);
                if (soc->serialHostHooks.write && soc->SerialEnabled())
                    soc->serialHostHooks.write(value,soc->serialHostHooks.context);
                if (soc->irHostHooks.write && soc->IrPowerEnabled() && pxaUartIrTransmitEnabled(soc->irUart))
                    soc->irHostHooks.write(value,soc->irHostHooks.context);
            },
            [](void* ctx) {
                auto* soc=static_cast<SocPXA*>(ctx);
                if (soc->serialHostHooks.pending && soc->SerialEnabled()) return soc->serialHostHooks.pending(soc->serialHostHooks.context);
                if (!pxaUartIrReceiveEnabled(soc->irUart) ||
                    (soc->GetDeviceType()==deviceTypeTG50 && !soc->IrPowerEnabled())) return false;
                return soc->irHostHooks.pending ? soc->IrPowerEnabled() && soc->irHostHooks.pending(soc->irHostHooks.context) : soc->irKeyboard.Pending();
            },
            nullptr, this);
    }
    sp.uarts[0] = ffUart;
    sp.uarts[1] = hwUart;
    sp.uarts[2] = stUart;
    sp.uarts[3] = btUart;

    dev = deviceSetup(deviceType, &sp, rescheduleCb, getEmuTime, kp, vSD, nandContent, nandSize,
                      &bufferNand);
    deviceSetTransportObserver(dev, RefreshTransportPins, this);
    if (spitz) {
        spitzOhci = std::make_unique<Pxa270Ohci>(mem, [this](bool active) { pxaIcInt(ic, PXA_I_USBH1, active); },
                                                   [this] { KickUsbHost(); });
        pxa270UdcUsePort2(udc2, [](void* context) {
            auto& soc = *static_cast<SocPXA*>(context);
            return !soc.PowerSleeping() && (pxaPwrClkClockMask(soc.pwrClk) & (1u << 11)) &&
                   pxaGpioInputLevel(soc.gpio, spitzUsbDeviceRole) && soc.UsbTestCableAttached() &&
                   pxaGpioGetState(soc.gpio, spitzUsbHostPower) != PxaGpioStateHigh;
        }, this, [](void* context) {
            static_cast<SocPXA*>(context)->RefreshSpitzUsbHost();
        });
        pxaGpioSetConfigurationObserver(gpio, [](void* context) {
            auto& soc = *static_cast<SocPXA*>(context);
            RefreshIrConfiguration(context);
            if (!soc.irReplacementDepth && !soc.restoringPowerState) soc.RefreshSpitzUsbHost();
        }, this);
        for (unsigned pin : {spitzUsbVbus, spitzUsbDeviceRole, spitzUsbHostPower}) {
            pxaGpioSetNotif(gpio, pin, [](void* context, uint32_t, bool, bool) {
                auto& soc = *static_cast<SocPXA*>(context);
                if (!soc.irReplacementDepth && !soc.restoringPowerState) {
                    pxa270UdcRefreshPort2(soc.udc2);
                    soc.RefreshSpitzUsbHost();
                }
            }, this);
        }
        pxaPwrClkSetClockObserver(pwrClk, this, [](void* context) {
            auto& soc = *static_cast<SocPXA*>(context);
            RefreshIrConfiguration(context);
            if (!soc.restoringPowerState) {
                pxa270UdcRefreshPort2(soc.udc2);
                soc.RefreshSpitzUsbHost();
            }
        });
    }
    // The default battery, full on the charger, on the board's pins before the power-on state is taken.
    deviceSetBattery(dev, battery);
    if (pxaI2sHasCodec(i2s)) scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 20_usec, 1);

    nand = sp.nand;

    ApplyHeadphones();
    ApplySdWriteProtect(false);
    pxaPwrClkConnectWakeSources(pwrClk, gpio, rtc, socRev == 2 ? kpc : nullptr);

    if (spitz) {
        deviceSetSdCardInserted(dev, false);
        deviceObserveSpitzSdPower(dev, [](void* context) {
            static_cast<SocPXA*>(context)->OnSpitzSdPowerChanged();
        }, this);
        spitzDirectBoot = deviceType != deviceTypeSpitz ||
                          *static_cast<const uint32_t*>(romData) == UINT32_MAX;
        pxaGpioSetPolledInput(gpio, 22, [](void* context) {
            auto* self = static_cast<SocPXA*>(context);
            const uint64_t now = self->GetTime() + self->scheduler->ElapsedNsec(
                cpuCyclesInProgress(self->cpu), self->runningCyclesPerSecond);
            return pxaLcdSpitzHsync(self->lcd, now, pxaPwrClkLcdHz(self->pwrClk));
        }, this);
        pxaGpioSetDrivenPin(gpio, 74, [](void* context) {
            auto* self = static_cast<SocPXA*>(context);
            const uint64_t now = self->GetTime() + self->scheduler->ElapsedNsec(
                cpuCyclesInProgress(self->cpu), self->runningCyclesPerSecond);
            return pxaLcdSpitzVsync(self->lcd, now, pxaPwrClkLcdHz(self->pwrClk));
        }, this);
        cpuSetVsyncWait(cpu, SpitzVsyncWaitCB, this);
        // Linux drops user code at every process switch; compiling only blocks reached 16 times
        // cut sync Fast time 17% on the busy replay.
        cpuSetJitHot(cpu, 16);
        // Every process's code sits at the same VAs; keep each one's by TTB across switches.
        cpuSetJitTtbTags(cpu, true);
        pxaUartSetFuncs(ffUart, nullptr, [](uint_fast16_t value, void*) {
            std::fputc(value & 0xff, stderr);
        }, nullptr, nullptr, nullptr);
    }

    if (deviceType == DeviceType5::deviceTypeTX)
        scheduler->ScheduleTask(SCHEDULER_TASK_AUX_3, 1_msec, 1);

    if (!powerOnState->Save(*this)) ERR("failed to capture power-on state");
    SdEject();
    if (spitzDirectBoot && !deferSpitzBoot) BootSpitzKernel(true, spitzFactoryReset);
}

bool SocPXA::MountMicrodrive(const char* path, bool writable, const char* mediaId) {
    return deviceMountMicrodrive(dev, path, writable, mediaId);
}

bool SocPXA::FlushMicrodrive() const { return deviceFlushMicrodrive(dev); }

bool SocPXA::ForEachMicrodriveChange(const CardBacking::OverlayFn& fn) const {
    return deviceForEachMicrodriveChange(dev, fn);
}

bool SocPXA::WriteMicrodriveBase(uint64_t offset, const void* data, size_t count) {
    return deviceWriteMicrodriveBase(dev, offset, data, count);
}

bool SocPXA::ResetMicrodriveOverlay() { return deviceResetMicrodriveOverlay(dev); }

bool SocPXA::InsertCompactFlash(bool writeProtected) {
    return deviceInsertCompactFlash(dev, writeProtected);
}

void SocPXA::EjectCompactFlash() { deviceEjectCompactFlash(dev); }

bool SocPXA::CompactFlashInserted() const { return deviceCompactFlashInserted(dev); }

bool SocPXA::SetSpitzCfNetwork(SpitzCfNetwork mode) {
    auto* socket = deviceSpitzPcmcia(dev);
    if (!socket) return false;
    const auto attached = GetSpitzCfNetwork();
    if (mode == SpitzCfNetwork::off) {
        spitzPcmciaEthernetTransmit(socket, nullptr, nullptr);
        spitzPcmciaWifiTransmit(socket, nullptr, nullptr);
        spitzPcmciaWifiNetworkAvailable(socket, false);
        spitzPcmciaEjectEthernet(socket);
        spitzPcmciaEjectWifi(socket);
        spitzCfRouter.reset();
        return true;
    }
    if (attached != SpitzCfNetwork::off && attached != mode) return false;
    if (spitzCfRouter) return true;

    auto router = std::make_unique<frondNet::WifiRouter>();
    if (!router->Valid()) return false;
    const bool wifi = mode == SpitzCfNetwork::wifi;
    if (attached == SpitzCfNetwork::off) {
        auto insert = wifi ? spitzPcmciaInsertWifi : spitzPcmciaInsertEthernet;
        if (!insert(socket)) return false;
    }

    spitzCfRouter = std::move(router);
    spitzCfPollAt = spitzCfTx = spitzCfRx = 0;
    auto setTransmit = wifi ? spitzPcmciaWifiTransmit : spitzPcmciaEthernetTransmit;
    setTransmit(socket, [](void* context, const uint8_t* frame, size_t size) {
        auto& soc = *static_cast<SocPXA*>(context);
        if (!soc.spitzCfRouter || soc.UsbHostIoPaused()) return;
        ++soc.spitzCfTx;
        soc.spitzCfRouter->Input(frame, size, soc.GetTime());
    }, this);
    if (wifi) spitzPcmciaWifiNetworkAvailable(socket, true);
    return true;
}

SpitzCfNetwork SocPXA::GetSpitzCfNetwork() const {
    auto* socket = deviceSpitzPcmcia(dev);
    if (!socket) return SpitzCfNetwork::off;
    if (spitzPcmciaEthernetInserted(socket)) return SpitzCfNetwork::ethernet;
    if (spitzPcmciaWifiInserted(socket)) return SpitzCfNetwork::wifi;
    return SpitzCfNetwork::off;
}

std::string SocPXA::SpitzCfNetworkState() const {
    const auto mode = GetSpitzCfNetwork();
    if (mode == SpitzCfNetwork::off) return "off";
    std::string state = mode == SpitzCfNetwork::wifi ? "wifi" : "ethernet";
    if (!spitzCfRouter) return state + " offline";
    if (mode == SpitzCfNetwork::wifi)
        state += spitzPcmciaWifiAssociated(deviceSpitzPcmcia(dev)) ? " associated" : " unassociated";
    return state + " tx=" + std::to_string(spitzCfTx) + " rx=" + std::to_string(spitzCfRx);
}

void SocPXA::SetCompactFlashWriteProtect(bool locked) {
    deviceSetCompactFlashWriteProtect(dev, locked);
}

void SocPXA::SetCompactFlashSwapOnLoad(bool allow) {
    deviceSetCompactFlashSwapOnLoad(dev, allow);
}

bool SocPXA::SetSpitzMmcCard(bool legacyMmc) {
    if (!deviceTypeIsZaurus5(GetDeviceType()) || (cardInserted && SpitzMmcCard() != legacyMmc)) return false;
    vsdSetLegacyMmc(vSD, legacyMmc);
    return true;
}

bool SocPXA::SpitzMmcCard() const { return vsdLegacyMmc(vSD); }

void SocPXA::ConfigureSpitzMemoryAndClocks() {
    const std::pair<uint32_t, uint32_t> registers[] = {
        {0x48000000, 0x1ac81ac9},  // MDCNFG
        {0x48000004, 0x001bc030},  // MDREFR
        {0x48000008, 0x7ff02dd8},  // MSC0
        {0x4800000c, 0x249434d4},
        {0x48000010, 0x7ff034d4},
        {0x48000014, 0x00000003},  // MECR
        {0x48000028, 0x00018786},  // MCMEM0
        {0x4800002c, 0x00018786},
        {0x48000030, 0x00020e06},  // MCATT0
        {0x48000034, 0x00020e06},
        {0x48000038, 0x00018f8e},  // MCIO0
        {0x4800003c, 0x00018f94},
        {0x48000040, 0x00020002},  // MDMRS
        {0x41300000, 0x02000210},  // CCCR
        {0x41300004, 0x00400240},  // CKEN
    };
    for (auto [address, value] : registers)
        if (!memAccess(mem, address, sizeof(value), true, &value))
            ERR("cannot set Spitz boot register 0x%08x", address);
    pxaPwrClkSetClockConfig(pwrClk, 0x9);
}

void SocPXA::BootSpitzKernel(bool rtcReset, bool factoryReset) {
    constexpr uint32_t paramsOffset = 0x100;
    constexpr uint32_t imageOffset = 0x800000;
    constexpr uint32_t stockMachineId = 0x135;
    const auto image = nandGetData(nand);
    const auto* raw = static_cast<const uint8_t*>(image.data);
    SpitzNandInfo info;
    // Older SL-C3000 images can boot with the stock partition sizes.
    if (!spitzReadNandInfo(raw, image.size, info)) {
        if (GetDeviceType() != deviceTypeSpitz) ERR("invalid Zaurus NAND partition table");
        info.bootBytes = 7u << 20;
        info.rootBytes = 5u << 20;
    }
    const auto bootK = std::to_string(info.bootBytes / 1024);
    const auto rootK = std::to_string(info.rootBytes / 1024);
    // The sibling MTD parser puts word fields directly after the partition names.
    // "flash", "root" and "home" occupy 16 bytes including their terminators.
    const char* bootLabel = GetDeviceType() == deviceTypeSpitz ? "smf" : "flash";
    std::string cmdline = "console=ttyS0 root=/dev/mtdblock2 mtdparts=sharpsl-nand:" +
                          bootK + "k@0k(" + bootLabel + ")," + rootK + "k@" + bootK +
                          "k(root),-(home) jffs2_orphaned_inodes=delete RTC_RESET=";
    cmdline += rtcReset ? '1' : '0';
    cmdline += " EQUIPMENT=4 LOGOLANG=1 DEFYEAR=2005 LOGO=1 LAUNCH=q";
    if (factoryReset) cmdline += " ZAURUS_RESET=HARD";
    std::vector<uint8_t> kernel;
    if (!spitzExtractKernel(raw, image.size, kernel) ||
        kernel.size() > ramSize - imageOffset) {
        ERR("Spitz NAND does not contain a stock zImage");
    }

    ConfigureSpitzMemoryAndClocks();

    // The Sharp loader leaves the legacy ARM parameter block here. The kernel
    // supplies the full 64 MiB bank in its Spitz fixup.
    constexpr uint32_t paramsSize = 0x900;
    constexpr uint32_t commandOffset = 0x500;
    constexpr uint8_t params[] = {
        0, 0x10, 0, 0,  // Page size
        0, 0x20, 0, 0,  // Page count
        0, 0, 0, 0,     // Ramdisk size
        13, 0, 0, 0,    // Flags
        255, 0, 0, 0,   // Root device
    };
    auto* bytes = static_cast<uint8_t*>(bufferMemory.buffer);
    memcpy(bytes + imageOffset, kernel.data(), kernel.size());
    memset(bytes + paramsOffset, 0, paramsSize);
    memcpy(bytes + paramsOffset, params, sizeof(params));
    memcpy(bytes + paramsOffset + commandOffset, cmdline.c_str(), cmdline.size() + 1);
    memoryBufferMarkRangeDirty(&bufferMemory, paramsOffset, paramsSize);
    memoryBufferMarkRangeDirty(&bufferMemory, imageOffset, kernel.size());
    cpuInvalidateCodeCache(cpu);
    cpuSetReg(cpu, 0, 0);
    cpuSetReg(cpu, 1, stockMachineId);
    cpuSetReg(cpu, 2, RAM_BASE + paramsOffset);
    cpuSetReg(cpu, 15, RAM_BASE + imageOffset);
}

uint32_t *SocPXA::GetPendingFrame(uint32_t &firstDirtyLine, uint32_t &lastDirtyLine) {
    firstDirtyLine = 0;
    lastDirtyLine = displayConfiguration.height - 1;

    return pxaLcdGetPendingFrame(lcd);
}

void SocPXA::ResetPendingFrame() { return pxaLcdResetPendingFrame(lcd); }

DeviceType5 SocPXA::GetDeviceType() { return deviceGetType(dev); }

DisplayMode SocPXA::GetDisplayMode() {
    return deviceConfigurationDefaultDisplayMode(deviceGetType(dev));
}

void SocPXA::SuspendTimerInterrupts(bool suspendInterrupts) {
    pxaTimrSuspendInterrupts(tmr, suspendInterrupts);
}

bool SocPXA::LcdEnabled() {
    if (deviceTypeIsZaurus5(GetDeviceType()) &&
        (PowerSleeping() || !pxaPwrClkLcdHz(pwrClk) || !deviceSpitzPanelBrightness(dev))) return false;
    return pxaLcdIsEnabled(lcd) && devicePanelEnabled(dev);
}
bool SocPXA::HoldSwitchSupported() const {
    return deviceProfile5(deviceGetType(dev))->frontend.holdSupported;
}
bool SocPXA::PressHotSync() {
    if (!deviceProfileHasHotSyncButton5(GetDeviceType())) return false;
    if (jammedKey != keyInvalid) return false;
    // Long enough for the E2 ROM to see it (150 ms is missed, 300 ms works) and short of the 5 s the E2 FIQ watchdog allows.
    JamKey(keyIdHotSync, 500);
    return true;
}
bool SocPXA::HoldSwitchOn() const { return deviceHoldSwitchOn(dev); }
bool SocPXA::BatterySupported() const { return deviceBatterySupported(dev); }
bool SocPXA::SetBattery(const BatteryPower& value) {
    if (!deviceSetBattery(dev, value)) return false;
    battery = value;
    return true;
}

bool SocPXA::SetSpitzPower(unsigned batteryPercent, bool acConnected, bool batteryDoorLocked) {
    const BatteryPower value{BatteryPower::Mode::level, batteryPercent, acConnected};
    if (!deviceSetSpitzPower(dev, value, batteryDoorLocked)) return false;
    battery = value;
    return true;
}

bool SocPXA::SetSpitzBatteryDoorLocked(bool locked) {
    return deviceSetSpitzBatteryDoorLocked(dev, locked);
}

bool SocPXA::GetSpitzPower(SpitzPowerState& state) const {
    return deviceGetSpitzPower(dev, state);
}

int SocPXA::HeadphoneDetectPin() const {
    const auto type = deviceGetType(dev);
    // The T|X DAL at 0x200960c8 and the E2 DAL at 0x200a3df6 read these pins.
    if (deviceTypeIsZaurus5(type)) return 116;
    if (type == deviceTypeTX) return 107;
    if (type == deviceTypeZire31 || deviceProfileIsE2Board5(type)) return 12;
    return -1;
}

bool SocPXA::HeadphonesSupported() const {
    const auto type = deviceGetType(dev);
    return deviceTypeIsZaurus5(type) || deviceProfileHasPalmBoardInputs5(type);
}

void SocPXA::ApplyHeadphones() {
    const int pin = HeadphoneDetectPin();
    if (pin >= 0) pxaGpioSetState(gpio, pin, HeadphonesIn());
    else if (deviceGetType(dev) == deviceTypeZire72) deviceSetCodecHeadphones(dev, headphones);
}

bool SocPXA::SetHeadphones(bool in) {
    if (!HeadphonesSupported()) return false;
    if (deviceTypeIsZaurus5(GetDeviceType())) deviceSetSpitzRemote(dev, false);
    headphones = in;
    ApplyHeadphones();
    return true;
}

bool SocPXA::SpitzRemoteInserted() const { return deviceSpitzRemoteInserted(dev); }

void SocPXA::SetSpitzRemote(bool inserted) {
    if (!deviceTypeIsZaurus5(GetDeviceType()) || SpitzRemoteInserted() == inserted) return;
    deviceSetSpitzRemote(dev, inserted);
    headphones = false;
    ApplyHeadphones();
}

bool SocPXA::SetSpitzRemoteKey(SpitzRemoteKey key, bool down) {
    return deviceTypeIsZaurus5(GetDeviceType()) && deviceSetSpitzRemoteKey(dev, key, down);
}

bool SocPXA::SetHoldSwitch(bool on) {
    if (!HoldSwitchSupported()) return false;
    // Host commands run on the owning SoC thread; this is a persistent external switch.
    deviceKey(dev, keyIdHold, on);
    return true;
}

uint32_t SocPXA::DispatchTicks(uint32_t clientType, uint32_t batchedTicks) {
    // Sleep stops the peripheral clocks. RTC and external input delivery remain live.
    if (PowerSleeping() && clientType != SCHEDULER_TASK_RTC && clientType != SCHEDULER_TASK_AUX_2)
        return 0;
    switch (clientType) {
        case SCHEDULER_TASK_TIMER:
            pxaTimrTick(tmr, batchedTicks);

            return pxaTimrNextBatch(tmr, sleeping ? UINT32_MAX : 32);

        case SCHEDULER_TASK_RTC:
            pxaRtcTick(rtc);
            if (pxaPwrClkWakePending(pwrClk)) ResumePowerSleep();
            return 1;

        case SCHEDULER_TASK_LCD: {
            const auto type = GetDeviceType();
            if (deviceTypeIsZaurus5(type))
                pxaLcdTickSpitz(lcd, GetTime(), pxaPwrClkLcdHz(pwrClk),
                                deviceSpitzPanelBrightness(dev), deviceSpitzPanelQvga(dev));
            else {
                if (type == deviceTypeZire31) {
                    // The ROM programs PWM0 with duty 15 (Low) or 44 (High) of period 56; High is full. Full until the period is set.
                    const auto regs = pxaPwmRegisters(pwm[0]);
                    pxaLcdSetBrightness(lcd, regs.period ? std::min<uint32_t>(255, 255 * regs.duty / 44) : 255);
                }
                pxaLcdTick(lcd);
            }
            return 1;
        }

        case SCHEDULER_TASK_I2S:
            if (pxaI2sHasCodec(i2s)) {
                for (uint32_t i = 0; i < batchedTicks; ++i) {
                    pxaI2sAdvance(i2s, 20000);
                    deviceAudioAdvance(dev, 20000);
                }
            }
            else pxaI2sPeriodic(i2s);
            return 1;

        case SCHEDULER_TASK_PCM:
            if (!syscallDispatchInProgress(syscallDispatch)) devicePcmPeriodic(dev);
            return (pcmSuspended && pcmEnabled && !fastAudioRouted) ? 0 : 1;

        case SCHEDULER_TASK_AUX_1:
            CycleBatch0();
            return Batch0Ticks();

        case SCHEDULER_TASK_AUX_2:
            // Complete controller fences even while the guest UART clock is off.
            deviceServiceBluetoothReset(dev);
            PumpEventQueues();
            if (PowerSleeping()) {
                if (pxaPwrClkWakePending(pwrClk)) ResumePowerSleep();
                return 1;
            }
            deviceNetworkPeriodic(dev);
            if (fastAudio) { fastAudio->Tick(GetTime()); UpdateFastAudioRoute(); }
            return 1;

        case SCHEDULER_TASK_AUX_3:
            // Install the bridge before the first guest PACE invocation. Once
            // active, a slower check catches OS reloads after guest resets.
            return PrepareM68kSupport() ? 1000 : 1;

        default:
            ERR("invalid client type\n");
    }
}

void SocPXA::OnSetFramebufferDirty() { pxaLcdSetFramebufferDirty(lcd); }

bool SocPXA::OnSleep() {
    if (PowerSleeping()) {
        if (spitzOhci) {
            pxa270UdcRefreshPort2(udc2);
            RefreshSpitzUsbHost();
        }
        deviceSuspendBluetooth(dev);
        if (!checkpointFenceDepth && !irReplacementDepth) deviceDisarmInput(dev);
        else microphoneInvalidatePending = true;
        if (irHostHooks.replaced && !usbHostPaused) irHostHooks.replaced(irHostHooks.context);
        if (serialHostHooks.replaced && !usbHostPaused) serialHostHooks.replaced(serialHostHooks.context);
        if (audioQueue) audioQueueClear(audioQueue);
        if (pxaI2sHasCodec(i2s)) pxaI2sOutputBoundary(i2s);
        if (fastAudio) { fastAudio->Sleep(); RestoreFastAudioRoute(); }
        pxaTimrSynchronize(tmr);
        cpuSetSlowPath(cpu, SLOW_PATH_REASON_RESCHEDULE);
        return true;
    }
    if (cpuHasPendingInterrupt(cpu)) return false;

    scheduler->RescheduleTaskAtLeast(SCHEDULER_TASK_TIMER, pxaTimrTicksToNextInterrupt(tmr));
    cpuSetSlowPath(cpu, SLOW_PATH_REASON_RESCHEDULE);

    return true;
}

void SocPXA::OnWakeup() {
    if(fastAudio) {fastAudio->Wake(GetTime());RestoreFastAudioRoute();}
    scheduler->RescheduleTaskAtLeast(SCHEDULER_TASK_TIMER, 1);
    cpuSetSlowPath(cpu, SLOW_PATH_REASON_RESCHEDULE);
}

bool SocPXA::PowerSleeping() const { return pxaPwrClkSleeping(pwrClk); }

void SocPXA::Wakeup(uint8_t wakeupSource) {
    // Interrupt-controller wake implements idle, not PWRMODE=3 sleep (3.6.9).
    if (PowerSleeping() || restoringPowerState) return;
    SoC::Wakeup(wakeupSource);
}

void SocPXA::LoadSleepReset(SavestateLoader<ChunkType>& loader) {
    // Use the same reset register values as cold boot, but only for reset domains
    // in PXA27x Table 3-2. Do not load RAM, flash, RTC, clocks, scheduler, VSD,
    // board peripherals, card identity or host configuration from this snapshot.
    cpuLoad(cpu, loader);
    pxaUartLoad(ffUart, loader, 0);
    pxaUartLoad(stUart, loader, 2);
    pxaUartLoad(btUart, loader, 3);
    for (unsigned i = 0; i < 3; ++i) pxaSspLoad(ssp[i], loader, i);
    pxaAC97Load(ac97, loader);
    pxaDmaLoad(dma, loader);
    pxaI2sLoad(i2s, loader);
    pxaI2cLoad(i2c, loader, 0);
    if (!pxaPwrClkRetainPowerI2c(pwrClk)) pxaI2cLoad(pwrI2c, loader, 1);
    pxaMemCtrlrLoad(memCtrl, loader);
    for (unsigned i = 0; i < 4; ++i) pxaPwmLoad(pwm[i], loader, i);
    if (!(pxaPwrClkSleepRetention(pwrClk) & 0x0c)) pxaTimrLoad(tmr, loader);
    pxaMmcLoad(mmc, loader);
    if (palmSdioWifi) palmSdioWifi->Card().AbortTransfer();
    pxaLcdLoad(lcd, loader);
    pxaImcLoad(imc, loader);
    pxa270UdcLoad(udc2, loader);
    pxa270wmmxLoad(wmmx, loader);
    pxaKpcSleepReset(kpc);
    deviceCameraSleepReset(dev);
    pxaGpioSleepReset(gpio);
    pxaIcLoad(ic, loader);
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartResync(uart);  // after deassertions from reset peripherals
    if (spitzOhci) spitzOhci->Load(loader);
    pxaRtcRefreshInterrupts(rtc);  // retained alarm lines survive the IC reset
}

void SocPXA::ResumePowerSleep() {
    ++powerWakes;
    if (socRev != 2) {
        ResumePowerSleep25x();
        return;
    }
    const uint32_t retention = pxaPwrClkSleepRetention(pwrClk);
    struct ResetDomains {
        SocPXA& soc;
        void Load(SavestateLoader<ChunkType>& loader) { soc.LoadSleepReset(loader); }
    } domains{*this};
    SavestateLoader<ChunkType> loader;
    if (!loader.Load(powerOnState->GetBuffer(), powerOnState->GetSize(), domains))
        ERR("failed to restore sleep-reset domains");

    // Unretained SRAM has undefined contents on hardware; choose zero deterministically.
    for (unsigned bank = 0; bank < 4; ++bank) {
        if (retention & (0x100u << bank)) continue;
        memset(bufferSram.buffer + bank * 0x10000, 0, 0x10000);
        memoryBufferMarkRangeDirty(&bufferSram, bank * 0x10000, 0x10000);
    }
    pxaPwrClkFinishSleep(pwrClk);
    RefreshSpitzUsbHost();
    if (spitzDirectBoot) {
        // CS0 sets up the retained SDRAM and enters the guest's physical PSPR
        // address after a sleep reset.
        uint32_t resumeAddress = 0;
        if (memAccess(mem, 0x40f00008, sizeof(resumeAddress), false, &resumeAddress) &&
            !(resumeAddress & 3) && resumeAddress >= RAM_BASE && resumeAddress - RAM_BASE < ramSize) {
            ConfigureSpitzMemoryAndClocks();
            uint32_t releaseHolds = 0x30;  // PSSR[PH] | PSSR[RDH]
            if (!memAccess(mem, 0x40f00004, sizeof(releaseHolds), true, &releaseHolds))
                ERR("cannot release Spitz sleep holds");
            cpuSetReg(cpu, 15, resumeAddress);
        }
    }
    // The Zires keep their NOR PACE patch. The TX finds it again in RAM.
    if (GetDeviceType() == deviceTypeTG50) {
        pacePatchInitTg50(pacePatch, ROM_BASE, romGetData(rom), romGetPeepholeBuffer(rom), romGetSize(rom));
    } else if (GetDeviceType() != deviceTypeZire31 && GetDeviceType() != deviceTypeZire72) {
        *pacePatch = {};
    }
    if (audioQueue) audioQueueClear(audioQueue);
    if (fastAudio) { fastAudio->Wake(GetTime()); RestoreFastAudioRoute(); }
    pxaLcdResetPaletteBuffer(lcd);
    pxaTimrRestartClock(tmr);
    scheduler->ScheduleTask(SCHEDULER_TASK_TIMER, 1_sec / 3250000ULL, 1);
    scheduler->ScheduleTask(SCHEDULER_TASK_LCD, 1_sec / (64 * 3 * 60), 1);
    scheduler->ScheduleTask(SCHEDULER_TASK_AUX_1, 36_sec / 3686400ULL, 1);
    scheduler->ScheduleTask(SCHEDULER_TASK_AUX_3, 1_msec, 1);
    if (pxaI2sHasCodec(i2s)) {
        pxaI2sSetClockEnabled(i2s, pxaPwrClkI2sClock(pwrClk), false);
        pxaI2sRefresh(i2s);
        scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 20_usec, 1);
    } else if (deviceI2sConnected()) scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 1_sec / 44100, 1);
    SchedulePcmTask();
    SoC::Wakeup(0);
}

void SocPXA::LoadSleepReset25x(SavestateLoader<ChunkType>& loader) {
    // PXA25x sleep exit (3.4.4) is a reset with RCSR[SMR] set. RTC, power manager,
    // clocks, SDRAM contents and board devices are kept; the units below take their
    // cold boot register values and the OS reprograms them on resume.
    cpuLoad(cpu, loader);
    pxaUartLoad(ffUart, loader, 0);
    pxaUartLoad(hwUart, loader, 1);
    pxaUartLoad(stUart, loader, 2);
    pxaUartLoad(btUart, loader, 3);
    pxaSspLoad(ssp[0], loader, 0);
    pxaSspLoad(ssp[1], loader, 1);
    if (socRev > 0) pxaSspLoad(ssp[2], loader, 2);
    pxaAC97Load(ac97, loader);
    pxaDmaLoad(dma, loader);
    pxaI2sLoad(i2s, loader);
    pxaI2cLoad(i2c, loader, 0);
    pxaMemCtrlrLoad(memCtrl, loader);
    pxaPwmLoad(pwm[0], loader, 0);
    pxaPwmLoad(pwm[1], loader, 1);
    deviceAudioSleepReset(dev);
    pxaTimrLoad(tmr, loader);
    pxaMmcLoad(mmc, loader);
    if (palmSdioWifi) palmSdioWifi->Card().AbortTransfer();
    pxaLcdLoad(lcd, loader);
    pxa255dspLoad(dsp, loader);
    pxa255UdcLoad(udc1, loader);
    pxaGpioSleepReset(gpio);
    pxaIcLoad(ic, loader);
    for (auto* uart : {ffUart, hwUart, stUart, btUart})
        if (uart) pxaUartResync(uart);
    pxaRtcRefreshInterrupts(rtc);
}

void SocPXA::ResumePowerSleep25x() {
    struct ResetDomains {
        SocPXA& soc;
        void Load(SavestateLoader<ChunkType>& loader) { soc.LoadSleepReset25x(loader); }
    } domains{*this};
    SavestateLoader<ChunkType> loader;
    if (!loader.Load(powerOnState->GetBuffer(), powerOnState->GetSize(), domains))
        ERR("failed to restore sleep-reset domains");

    pxaPwrClkFinishSleep(pwrClk);
    if (GetDeviceType() == DeviceType5::deviceTypeTG50)
        pacePatchInitTg50(pacePatch, ROM_BASE, romGetData(rom),
                         romGetPeepholeBuffer(rom), romGetSize(rom));
    // The boot code clears RAM before it enables SDRAM; on hardware those writes are
    // lost while SDRAM is still in self-refresh.
    pxaMemCtrlrHoldSdram(memCtrl);
    if(fastAudio) {fastAudio->Wake(GetTime());RestoreFastAudioRoute();}
    if (audioQueue) audioQueueClear(audioQueue);
    pxaLcdResetPaletteBuffer(lcd);
    pxaTimrRestartClock(tmr);
    scheduler->ScheduleTask(SCHEDULER_TASK_TIMER, 1_sec / 3686400ULL, 1);
    scheduler->ScheduleTask(SCHEDULER_TASK_LCD, 1_sec / (64 * 3 * 60), 1);
    scheduler->ScheduleTask(SCHEDULER_TASK_AUX_1, 36_sec / 3686400ULL, 1);
    if (pxaI2sHasCodec(i2s)) {
        pxaI2sSetClockEnabled(i2s, pxaPwrClkI2sClock(pwrClk), false);
        pxaI2sRefresh(i2s);
        scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 20_usec, 1);
    } else if (deviceI2sConnected()) scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 1_sec / 44100, 1);
    SchedulePcmTask();
    SoC::Wakeup(0);
}

void SocPXA::OnSetAudioQueue(struct AudioQueue *audioQueue) {
    if (fastAudio) fastAudio->SetQueue(audioQueue);
    const auto device = GetDeviceType();
    const bool pcmOff = !pcmEnabled && (device == deviceTypeTG50 || deviceTypeIsZaurus5(device));
    const bool fenced = audioOutputFenced || checkpointFenceDepth || fastAudioRouted ||
                        (fastAudio && fastAudio->OutputFenced());
    deviceSetAudioQueue(dev, pcmOff || fenced ? nullptr : audioQueue);
}

void SocPXA::OnSetPcmOutputEnabled() {
    if (GetDeviceType() == deviceTypeTG50 || deviceTypeIsZaurus5(GetDeviceType())) RestoreFastAudioRoute();
    if (fastAudio) fastAudio->RestartOutput();
    SchedulePcmTask();
}

void SocPXA::OnSetPcmSuspended() {
    if (!pcmEnabled || fastAudioRouted) return;

    scheduler->RescheduleTask(SCHEDULER_TASK_PCM, pcmSuspended ? 0 : 1);
    if (!pcmSuspended) cpuSetSlowPath(cpu, SLOW_PATH_REASON_RESCHEDULE);
}

bool SocPXA::SupportsPalmWifi() {
    const auto type = GetDeviceType();
    return type == deviceTypeZire72 || type == deviceTypeE2 || e3WifiCompatible;
}

bool SocPXA::InsertPalmWifi() {
    if (SdInserted() || palmSdioWifi || !SupportsPalmWifi()) return false;
    palmSdioWifi = std::make_unique<PalmSdioWifi>(networkSimulation, e3WifiCompatible);
    pxaMmcInsertSdio(mmc, &palmSdioWifi->Card());
    deviceSetSdCardInserted(dev, true);
    return true;
}

void SocPXA::EjectPalmWifi() {
    if (!palmSdioWifi) return;
    pxaMmcInsertSdio(mmc, nullptr);
    palmSdioWifi.reset();
    deviceSetSdCardInserted(dev, false);
}

bool SocPXA::Save() {
    // Ejection removes the chunk, and BAP records change its size.
    if (SupportsPalmWifi()) savestate->Reset();
    return SocGeneric<SocPXA>::Save();
}

bool SocPXA::LoadPalmWifi(SavestateLoader<ChunkType>& loader) {
    if (loader.HasChunk(ChunkType::palmSdioWifi)) {
        if (!SupportsPalmWifi() || SdInserted()) {
            loader.NotifyError();
            return false;
        }
        auto restored = std::make_unique<PalmSdioWifi>(networkSimulation, e3WifiCompatible);
        if (!restored->Load(loader)) return false;
        if (palmSdioWifi) restored->TakeHost(*palmSdioWifi);
        else if (displacedPalmSdioWifi) restored->TakeHost(*displacedPalmSdioWifi);
        palmSdioWifi = std::move(restored);
        displacedPalmSdioWifi.reset();
        pxaMmcRestoreSdio(mmc, &palmSdioWifi->Card());
    } else if (palmSdioWifi) {
        // A later load callback can still fail. Keep the router until the load commits.
        displacedPalmSdioWifi = std::move(palmSdioWifi);
        pxaMmcRestoreSdio(mmc, nullptr);
        if (SdInserted()) pxaMmcInsert(mmc, vSD);
    }
    return true;
}

void SocPXA::ApplySdWriteProtect(bool inserted) {
    const auto type = GetDeviceType();
    if (!deviceProfileSdWriteProtection5(type)) return;
    const bool locked = inserted && sdProtected;
    vsdSetWriteProtect(vSD, locked);
    if (type == deviceTypeZire31) return;
    // Sharp's stock pxa_sd_write_protected reads an active-high switch on GPIO81.
    const unsigned pin = deviceTypeIsZaurus5(type) ? 81 : (deviceProfileIsE2Board5(type) ? 51 : 115);
    pxaGpioSetState(gpio, pin, locked);
}

void SocPXA::SetSdWriteProtect(bool on) {
    sdProtected = on;
    ApplySdWriteProtect(cardInserted);
}

void SocPXA::OnSdInsert() {
    EjectPalmWifi();
    vsdReset(vSD, sdCardSectorCount());
    ApplySdWriteProtect(true);
    if (!deviceTypeIsZaurus5(GetDeviceType()) || deviceSpitzSdPowered(dev)) pxaMmcInsert(mmc, vSD);
    deviceSetSdCardInserted(dev, true);
}

void SocPXA::OnSdRemount() {
    if (deviceTypeIsZaurus5(GetDeviceType())) {
        pxaMmcRestoreMemoryCard(mmc, deviceSpitzSdPowered(dev) ? vSD : nullptr);
        deviceSetSdCardInserted(dev, true);
    } else {
        pxaMmcInsert(mmc, vSD);
    }
}

void SocPXA::OnSpitzSdPowerChanged() {
    if (!cardInserted) return;
    const bool powered = deviceSpitzSdPowered(dev);
    vsdReset(vSD, powered ? sdCardSectorCount() : 0);
    ApplySdWriteProtect(true);
    pxaMmcInsert(mmc, powered ? vSD : nullptr);
}

std::optional<bool> SocPXA::SdRemovalHandled() {
    if (GetDeviceType() == deviceTypeTG50) return std::nullopt;
    return !cardInserted && pxaMmcClockStoppedSinceRemoval(mmc);
}

void SocPXA::OnSdEject() {
    vsdReset(vSD, 0);
    pxaMmcInsert(mmc, nullptr);
    ApplySdWriteProtect(false);
    deviceSetSdCardInserted(dev, false);
}

// USB cable detect: Linux palmtx.h TX GPIO13 and palmte2.h E2 GPIO35 are active low; the Zire's
// GPIO15 is active high (palmz72.c palm27x_udc_init(15, 95, 0)). Sharp's pxa_bi uses active-high VBUS.
static int UsbDetectPin(DeviceType5 type) {
    return type==deviceTypeTX ? 13 : deviceProfileIsE2Board5(type) ? 35 : type==deviceTypeZire72 ? 15 : -1;
}

static bool UsbDetectActiveHigh(DeviceType5 type) {
    return type == deviceTypeZire72;
}

uint16_t SocPXA::Tg50ConnectorAux() { return deviceTg50AccessoryAuxCode(dev); }

void SocPXA::RefreshSpitzUsbHost() {
    if (!spitzOhci) return;
    const bool clock = !PowerSleeping() && (pxaPwrClkClockMask(pwrClk) & (1u << 10));
    // Sharp selects port 2 in UP2OCR and sets the power latch even with GPIO37 left as an input.
    const bool power = spitzOhci->Attached() && !pxaGpioInputLevel(gpio, spitzUsbDeviceRole) &&
                       pxa270UdcPort2HostSelected(udc2) &&
                       pxaGpioGetState(gpio, spitzUsbHostPower) != PxaGpioStateLow;
    spitzOhci->SetBus(clock, power, GetTime());
}

bool SocPXA::SetSpitzUsbDrive(const std::string& path) {
    if (!spitzOhci) return false;
    if (path.empty()) {
        spitzOhci->Eject();
        pxaGpioSetState(gpio, spitzUsbDeviceRole, true);
    } else {
        if (UsbTestCableAttached() || !spitzOhci->OpenDrive(path)) return false;
        pxaGpioSetState(gpio, spitzUsbDeviceRole, false);
    }
    RefreshSpitzUsbHost();
    return true;
}

bool SocPXA::SpitzUsbDriveAttached() const {
    return spitzOhci && spitzOhci->Attached();
}

std::string SocPXA::SpitzUsbHostState() const {
    return spitzOhci ? spitzOhci->Diagnostics() : "off";
}

bool SocPXA::SetUsbTestCable(bool connected) {
    if (deviceTypeIsZaurus5(GetDeviceType())) {
        if (connected && SpitzUsbDriveAttached()) return false;
        spitzUsbCableAttached = connected;
        pxaGpioSetState(gpio, spitzUsbVbus, connected);
        return true;
    }
    if (GetDeviceType() == deviceTypeTG50) {
        // One accessory on the connector: the pad's ID resistor stays while it's in.
        if (gamepad.Attached()) return !connected;
        deviceTg50SetUsbCable(dev, connected);
        return true;
    }
    if (GetDeviceType() == deviceTypeZire31) {
        deviceSetZire31UsbCable(dev, connected);
        return true;
    }
    const int pin=UsbDetectPin(GetDeviceType());
    if(pin<0)return false;
    pxaGpioSetState(gpio, pin, UsbDetectActiveHigh(GetDeviceType()) ? connected : !connected);
    return true;
}

bool SocPXA::UsbTestCableAttached() {
    if (deviceTypeIsZaurus5(GetDeviceType())) return spitzUsbCableAttached;
    if (GetDeviceType() == deviceTypeTG50) return deviceTg50UsbCableAttached(dev);
    if (GetDeviceType() == deviceTypeZire31) return deviceZire31UsbCableAttached(dev);
    const int pin=UsbDetectPin(GetDeviceType());
    return pin>=0 && pxaGpioInputLevel(gpio,pin)==UsbDetectActiveHigh(GetDeviceType());
}

void SocPXA::KickUsbHost() {
    scheduler->RescheduleTask(SCHEDULER_TASK_AUX_1, 1);
    cpuSetSlowPath(cpu, SLOW_PATH_REASON_RESCHEDULE);
}

void SocPXA::OnTouch(int x, int y) { deviceTouch(dev, x, y); }

bool SocPXA::SetSpitzLid(bool closed, bool swivelled) {
    if (!deviceTypeIsZaurus5(deviceGetType(dev))) return false;
    deviceSetSpitzLid(dev, closed, swivelled);
    return true;
}

bool SocPXA::SpitzLidClosed() const {
    return deviceTypeIsZaurus5(deviceGetType(dev)) && deviceSpitzLidClosed(dev);
}

bool SocPXA::SpitzSwivelled() const {
    return deviceTypeIsZaurus5(deviceGetType(dev)) && deviceSpitzSwivelled(dev);
}

bool SocPXA::HoldKeyEvent(const KeyEvent& event) {
    const auto type = GetDeviceType();
    const bool zire = type == deviceTypeZire31 || type == deviceTypeZire72;
    if ((!zire && type != deviceTypeTX) || event.key != keyIdPower) return false;
    const uint64_t now = GetTime();
    // The Zire's and TX's DAL stay awake only if power is still held after the wake (about
    // 130 ms on the Zire, 80 ms isn't enough on the TX), so a short press is held for 250 ms.
    if (!event.keyDown) return powerKeyDownAt && now < powerKeyDownAt + 250_msec;
    if (!zire) return false;
    // A press while the DAL goes to sleep (LCD already off) puts it in a sleep that only a held
    // key wakes, so the press waits until the Zire is asleep, for 3 s at most.
    if (PowerSleeping() || LcdEnabled()) { powerPressHeldSince = 0; return false; }
    if (!powerPressHeldSince) powerPressHeldSince = now;
    if (now < powerPressHeldSince + 3_sec) return true;
    powerPressHeldSince = 0;
    return false;
}

void SocPXA::OnEngageKey(KeyId key, bool down) {
    if (key >= keyIdPadUp && key <= keyIdPadHold && !deviceTypeIsZaurus5(GetDeviceType())) {
        // The pad's buttons only reach the guest through the pad.
        if (gamepad.Key(key, down, GetTime())) RescheduleCB(this, RESCHEDULE_TASK_UART);
        SyncGamepadLine();
        return;
    }
    if (key == keyIdPower && down) powerKeyDownAt = GetTime();
    deviceKey(dev, key, down);
    keypadKeyEvt(kp, key, down);
}

AudioInputDemand SocPXA::MicrophoneDemand() { return deviceInputDemand(dev); }

void SocPXA::SetMicrophoneSource(const AudioInputSource *source) {
    deviceSetInputSource(dev, source);
    if (PowerSleeping()) deviceDisarmInput(dev);
}

void SocPXA::SetCameraSource(const CameraSource *source) {
    deviceSetCameraSource(dev, source);
    if (PowerSleeping()) deviceDisarmInput(dev);
}

void SocPXA::OnBeforeReset() {
    reinsertPalmWifi = PalmWifiInserted();
    EjectPalmWifi();
    if (!checkpointFenceDepth && !irReplacementDepth) deviceDisarmInput(dev);
    else microphoneInvalidatePending = true;
    resetRtc = pxaRtcRetained(rtc);
    resetHold = deviceHoldSwitchOn(dev);
    resetSpitzLidClosed = SpitzLidClosed();
    resetSpitzSwivelled = SpitzSwivelled();
    if (deviceTypeIsZaurus5(GetDeviceType())) resetSpitzMmcCard = SpitzMmcCard();
    deviceBeginReset(dev);
}

void SocPXA::OnReset() {
    deviceEndReset(dev);
    resetSpitzMmcCard.reset();
    if (std::exchange(reinsertPalmWifi, false)) InsertPalmWifi();
    if (resetHold) deviceKey(dev, keyIdHold, true);
    if (deviceTypeIsZaurus5(GetDeviceType())) SetSpitzLid(resetSpitzLidClosed, resetSpitzSwivelled);
    pxaLcdResetPaletteBuffer(lcd);
    if (nand) nandResetPageBuffer(nand);
    // RAM-backed stores retain their reset-pin cause and running RTC. A power-on
    // cause lets the small ROM invalidate the store on boards that request it.
    if (GetDeviceType() == deviceTypeZire31 || GetDeviceType() == deviceTypeZire72 ||
        GetDeviceType() == deviceTypeTG50 || deviceTypeIsZaurus5(GetDeviceType())) {
        pxaPwrClkSetResetCause(pwrClk, powerOnReset ? 1 : 8);
        pxaRtcRestoreRetained(rtc, resetRtc);
    }
    if (GetDeviceType() == deviceTypeTG50) {
        pacePatchInitTg50(pacePatch, ROM_BASE, romGetData(rom), romGetPeepholeBuffer(rom), romGetSize(rom));
        cpuInvalidateCodeCache(cpu);
    }
    if (spitzDirectBoot) BootSpitzKernel(powerOnReset);
    powerOnReset = false;
    powerKeyDownAt = powerPressHeldSince = 0;
}

void SocPXA::OnLoad(SavestateLoader<ChunkType> &loader) {
    // Load callbacks rebuild host registrations and IRQ wiring. They must not
    // discard the restored XScale fetch buffers or add a spurious scheduler kick
    // when returning to the same checkpointed guest timeline.
    struct CheckpointCpuGuard {
        ArmCpu* cpu;
        bool checkpoint;
        uint32_t reasons;
        uint32_t fetch[ICACHE_FETCH_STATE_WORDS];
        CheckpointCpuGuard(ArmCpu* cpu,bool checkpoint):cpu(cpu),checkpoint(checkpoint),reasons(cpuGetSlowPathReason(cpu)) {
            if(checkpoint)cpuGetInstructionFetchState(cpu,fetch);
        }
        ~CheckpointCpuGuard() {
            if(!checkpoint)return;
            if(!cpuRestoreInstructionFetchState(cpu,fetch))std::abort();
            if(reasons&SLOW_PATH_REASON_RESCHEDULE)cpuSetSlowPath(cpu,SLOW_PATH_REASON_RESCHEDULE);
            else cpuClearSlowPath(cpu,SLOW_PATH_REASON_RESCHEDULE);
        }
    } checkpointCpuGuard{cpu,RestoringCheckpoint()};
    // Emulated time starts again from the loaded state; a checkpoint restores these with the input.
    if (!RestoringCheckpoint()) powerKeyDownAt = powerPressHeldSince = 0;
    restoringPowerState = true;
    pxaPwrClkRestoreInProgress(pwrClk, true);
    struct RestoreGuard {
        SocPXA& soc;
        ~RestoreGuard() {
            soc.restoringPowerState = false;
            pxaPwrClkRestoreInProgress(soc.pwrClk, false);
        }
    } restoreGuard{*this};
    vsdLoad(vSD, loader);
    if (resetSpitzMmcCard) vsdSetLegacyMmc(vSD, *resetSpitzMmcCard);

    pxaUartLoad(ffUart, loader, 0);
    if (socRev != 2) pxaUartLoad(hwUart, loader, 1);
    pxaUartLoad(stUart, loader, 2);
    irKeyboard.Load(loader);
    gamepad.Load(loader);
    pxaUartLoad(btUart, loader, 3);

    pxaSspLoad(ssp[0], loader, 0);
    pxaSspLoad(ssp[1], loader, 1);
    if (socRev > 0) pxaSspLoad(ssp[2], loader, 2);

    pxaGpioLoad(gpio, loader);
    pxaAC97Load(ac97, loader);
    pxaDmaLoad(dma, loader);
    pxaI2sLoad(i2s, loader);
    pxaI2cLoad(i2c, loader, 0);
    pxaIcLoad(ic, loader);
    if (deviceTypeIsZaurus5(GetDeviceType())) {
        // The current cable drives VBUS even if the saved session had a different cable.
        pxaGpioSetState(gpio, spitzUsbVbus, spitzUsbCableAttached);
        pxaGpioSetState(gpio, spitzUsbDeviceRole, !spitzOhci->Attached());
        spitzOhci->Load(loader);
    }
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartResync(uart);
    pxaMemCtrlrLoad(memCtrl, loader);
    pxaPwrClkLoad(pwrClk, loader);
    if (socRev == 2) pxaI2cLoad(pwrI2c, loader, 1);
    if (deviceTypeIsZaurus5(GetDeviceType())) {
        auto chunk = loader.GetChunkOrFail(ChunkType::spitzRegulator, 0, "Spitz core regulator");
        if (!chunk) return;
        LoadChunkHelper helper(*chunk);
        helper.Do(decltype(helper)::Pack8() << spitzRegulatorPhase << spitzRegulatorVoltage);
        if (spitzRegulatorPhase > 2) loader.NotifyError();
    }

    pxaPwmLoad(pwm[0], loader, 0);
    pxaPwmLoad(pwm[1], loader, 1);
    if (socRev == 2) {
        pxaPwmLoad(pwm[2], loader, 2);
        pxaPwmLoad(pwm[3], loader, 3);
    }

    pxaTimrLoad(tmr, loader);
    if (!LoadPalmWifi(loader)) return;
    pxaMmcLoad(mmc, loader);
    pxaRtcLoad(rtc, loader);
    pxaLcdLoad(lcd, loader);

    if (socRev < 2) {
        pxa255dspLoad(dsp, loader);
        pxa255UdcLoad(udc1, loader);
    } else {
        pxaImcLoad(imc, loader);
        pxaKpcLoad(kpc, loader);
        pxa270UdcLoad(udc2, loader);
        pxa270wmmxLoad(wmmx, loader);
    }

    if (pxaI2sHasCodec(i2s))
        pxaI2sSetClockEnabled(i2s, pxaPwrClkI2sClock(pwrClk), false);
    deviceLoad(dev, loader, RestoringCheckpoint());
    if (deviceTypeIsZaurus5(GetDeviceType())) {
        pxaMmcRestoreMemoryCard(mmc, cardInserted && deviceSpitzSdPowered(dev) ? vSD : nullptr);
        deviceSetSdCardInserted(dev, cardInserted);
    }
    if (palmSdioWifi) {
        deviceSetSdCardInserted(dev, true);
        pxaMmcSdioIrqChanged(mmc);
    }
    ApplyHeadphones();
    ApplySdWriteProtect(cardInserted);
    // The loaded GPIO and AUX already match the loaded pad. The hooks are wiring: the pad takes them
    // unless a host endpoint holds the line, which leaves the connector empty instead.
    if (gamepad.Attached() && (!GamepadSupported() || (serialHostHooks.context && serialHostHooks.context != this) ||
                               irHostHooks.context || irKeyboard.Attached())) {
        fprintf(stderr, "game controller: the connector is in use, loaded without the pad\n");
        gamepad.Detach();
        if (GetDeviceType() == deviceTypeTG50) {
            deviceTg50SetConnectorEmpty(dev);
            pxaGpioSetState(gpio, 3, true);
        }
    }
    if (gamepad.Attached()) InstallGamepadHooks();
    else if (serialHostHooks.context == this) serialHostHooks = {};
    gamepadLineLow = gamepad.LineLow();
    if (pxaI2sHasCodec(i2s)) {
        if (!pxaI2sClockStateValid(i2s)) loader.NotifyError();
        pxaI2sRefresh(i2s);
        if (pxaI2sLegacyState(i2s))
            scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 20_usec, PowerSleeping() ? 0 : 1);
        else if (!scheduler->TaskPeriodIs(SCHEDULER_TASK_I2S, 20_usec)) loader.NotifyError();
    }
    if (PowerSleeping() && !sleeping) { loader.NotifyError(); return; }
    if (GetDeviceType() == deviceTypeTG50 &&
        !pacePatchInitTg50(pacePatch, ROM_BASE, romGetData(rom), romGetPeepholeBuffer(rom), romGetSize(rom)) &&
        cpuIsModePace(cpu)) {
        loader.NotifyError();
        return;
    }
    if (GetDeviceType() == DeviceType5::deviceTypeTX) {
        if (!RestoringCheckpoint())
            scheduler->ScheduleTask(SCHEDULER_TASK_TIMER, 1_sec / 3250000ULL, PowerSleeping() ? 0 : 1);
        *pacePatch = {};
        if (!PrepareM68kSupport() && cpuIsModePace(cpu)) {
            loader.NotifyError();
            return;
        }
    }
    if (!RestoringCheckpoint()) {
        // Full session replacement discards host inputs from the previous guest.
        // Checkpoint rollback instead restores these from its host-side snapshot.
        penEventQueue->Clear();
        keyEventQueue->Clear();
        penDown = false;
        if (GetDeviceType() == DeviceType5::deviceTypeTX || GetDeviceType() == DeviceType5::deviceTypeZire72) {
            for (unsigned key = keyIdHard1; key <= keyIdPower; ++key)
                deviceKey(dev, key, false);
            deviceKey(dev, keyIdVoice, false);
        }
    }
    if (audioQueue) audioQueueClear(audioQueue);
    if (fastAudio) {
        fastAudio->GuestLoaded(RestoringCheckpoint());
        if(!RestoringCheckpoint() && PowerSleeping())fastAudio->Sleep();
        if(RestoringCheckpoint())RestoreFastAudioRoute();else UpdateFastAudioRoute();
    }

    if (!RestoringCheckpoint()) {
        SchedulePcmTask();
        keypadReset(kp);
        UpdateSchedulePcm();
    }
    SetFramebufferDirty();
}

template <typename T>
void SocPXA::OnSave(T &savestate) {
    if (palmSdioWifi) palmSdioWifi->Save(savestate);
    vsdSave(vSD, savestate);

    pxaUartSave(ffUart, savestate, 0);
    if (socRev != 2) pxaUartSave(hwUart, savestate, 1);
    pxaUartSave(stUart, savestate, 2);
    irKeyboard.Save(savestate);
    gamepad.Save(savestate);
    pxaUartSave(btUart, savestate, 3);

    pxaSspSave(ssp[0], savestate, 0);
    pxaSspSave(ssp[1], savestate, 1);
    if (socRev > 0) pxaSspSave(ssp[2], savestate, 2);

    pxaGpioSave(gpio, savestate);
    pxaAC97Save(ac97, savestate);
    pxaDmaSave(dma, savestate);
    pxaI2sSave(i2s, savestate);
    pxaI2cSave(i2c, savestate);
    pxaIcSave(ic, savestate);
    pxaMemCtrlrSave(memCtrl, savestate);
    pxaPwrClkSave(pwrClk, savestate);
    if (socRev == 2) pxaI2cSave(pwrI2c, savestate, 1);
    if (spitzOhci) {
        spitzOhci->Save(savestate);
        auto chunk = savestate.GetChunk(ChunkType::spitzRegulator, 0);
        if (!chunk) ERR("cannot allocate Spitz core regulator state");
        SaveChunkHelper helper(*chunk);
        helper.Do(typename decltype(helper)::Pack8() << spitzRegulatorPhase << spitzRegulatorVoltage);
    }

    pxaPwmSave(pwm[0], savestate, 0);
    pxaPwmSave(pwm[1], savestate, 1);
    if (socRev == 2) {
        pxaPwmSave(pwm[2], savestate, 2);
        pxaPwmSave(pwm[3], savestate, 3);
    }

    pxaTimrSave(tmr, savestate);
    pxaMmcSave(mmc, savestate);
    pxaRtcSave(rtc, savestate);
    pxaLcdSave(lcd, savestate, socRev == 2);

    if (socRev < 2) {
        pxa255dspSave(dsp, savestate);
        pxa255UdcSave(udc1, savestate);
    } else {
        pxaImcSave(imc, savestate);
        pxaKpcSave(kpc, savestate);
        pxa270UdcSave(udc2, savestate);
        pxa270wmmxSave(wmmx, savestate);
    }

    deviceSave(dev, savestate);
}

void SocPXA::AllocateBuffers() {
    size_t memoryBufferSize = ramBackingSize + 2 * MEMORY_BUFFER_GRANULARITY;
    if (socRev == 2) memoryBufferSize += SRAM_SIZE;

    bool success = memoryBufferAllocate(&bufferMemory, memoryBufferSize);

    size_t offset = ramBackingSize;

    success = success && memoryBufferGetSubBuffer(&bufferMemory, &bufferNand, offset,
                                                  MEMORY_BUFFER_GRANULARITY);
    offset += MEMORY_BUFFER_GRANULARITY;

    success = success && memoryBufferGetSubBuffer(&bufferMemory, &bufferLcd, offset,
                                                  MEMORY_BUFFER_GRANULARITY);
    offset += MEMORY_BUFFER_GRANULARITY;

    if (socRev == 2)
        success =
            success && memoryBufferGetSubBuffer(&bufferMemory, &bufferSram, offset, SRAM_SIZE);

    if (!success) ERR("failed to allocate memory buffers");
}

void SocPXA::SetupScheduler() {
    // PXA27x OSCR0 runs at 3.25 MHz; PXA25x uses 3.6864 MHz.
    scheduler->ScheduleTask(SCHEDULER_TASK_TIMER,
                            1_sec / (socRev == 2 ? 3250000ULL : 3686400ULL), 1);

    // RTC: 1 Hz
    scheduler->ScheduleTask(SCHEDULER_TASK_RTC, 1_sec, 1);

    // LCD: one frame every 64 ticks, 3 ticks per frame, 60 FPS -> 11.52 kHz
    scheduler->ScheduleTask(SCHEDULER_TASK_LCD, 1_sec / (64 * 3 * 60), 1);

    // Periodic tasks 0: every 36 timer ticks -> 102.4 kHz
    scheduler->ScheduleTask(SCHEDULER_TASK_AUX_1, 36_sec / 3686400ULL, 1);

    // PCM -> run at 44.3 kHz (higher than 44.1 kHz to create backpressure and
    // avoid underruns)
    scheduler->ScheduleTask(SCHEDULER_TASK_PCM, 1_sec / PCM_HZ_DISABLED, 1);

    if (pxaI2sHasCodec(i2s)) scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 20_usec, 1);
    else if (deviceI2sConnected()) {
        // I2S -> run at 44.1 kHz
        scheduler->ScheduleTask(SCHEDULER_TASK_I2S, 1_sec / 44100, 1);
    }

    // Pump event queues: 30 Hz
    scheduler->ScheduleTask(SCHEDULER_TASK_AUX_2, 1_sec / 30, 1);
}

void SocPXA::SchedulePcmTask() { UpdateSchedulePcm(); }

std::function<void()> SocPXA::CapturePeripheralInput() {
    auto keypad = keypadCaptureInput(kp);
    auto device = deviceCaptureInput(dev);
    auto usbDrive = spitzOhci ? spitzOhci->CaptureDriveState() : std::function<void()>{};
    // InputCheckpoint exists before checkpointed guest work and before a load.
    // Sharing the scope through the restoration closure fences output until the
    // checkpoint lifetime ends, including refused-load recovery.
    struct AudioScope {
        SocPXA& soc;
        FastAudio& audio;
        uint64_t token;
        AudioScope(SocPXA& soc,FastAudio& audio):soc(soc),audio(audio),token(audio.BeginAudioCheckpoint()) {
            soc.RestoreFastAudioRoute();
        }
        ~AudioScope() {audio.EndAudioCheckpoint(token);soc.RestoreFastAudioRoute();}
        void Restore() {audio.RestoreAudioCheckpoint(token);soc.RestoreFastAudioRoute();}
    };
    std::shared_ptr<AudioScope> audio;
    if(fastAudio)audio=std::make_shared<AudioScope>(*this,*fastAudio);
    // Fences the microphone and audio output while checkpointed guest work runs.
    struct FenceScope {
        SocPXA& soc;
        bool previousInvalidation;
        std::weak_ptr<int> lifetime;
        explicit FenceScope(SocPXA& soc) : soc(soc), previousInvalidation(soc.microphoneInvalidatePending), lifetime(soc.checkpointLifetime) {
            ++soc.checkpointFenceDepth;
            deviceFenceInput(soc.dev, true);
            soc.RestoreFastAudioRoute();
        }
        ~FenceScope() {
            if (lifetime.expired()) return;
            --soc.checkpointFenceDepth;
            if (!soc.checkpointFenceDepth && !soc.irReplacementDepth &&
                (soc.PowerSleeping() || soc.microphoneInvalidatePending)) {
                deviceDisarmInput(soc.dev);
                soc.microphoneInvalidatePending = false;
            }
            deviceFenceInput(soc.dev, false);
            soc.RestoreFastAudioRoute();
        }
    };
    std::shared_ptr<FenceScope> fence;
    if (checkpointFence) fence = std::make_shared<FenceScope>(*this);
    const uint64_t keyDownAt=powerKeyDownAt, heldSince=powerPressHeldSince;
    std::weak_ptr<int> lifetime = checkpointLifetime;
    return [this, keypad, device, usbDrive, audio, fence, keyDownAt, heldSince, lifetime] {
        if (lifetime.expired()) return;
        if(audio)audio->Restore();
        if(fence) microphoneInvalidatePending = fence->previousInvalidation;
        keypad();device();
        if (usbDrive) usbDrive();
        powerKeyDownAt=keyDownAt;powerPressHeldSince=heldSince;
    };
}

// External UART clients are suspended while a load is tried. A refused load keeps
// them, since the guest carries on as it was.
void SocPXA::DiscardMemoryStickSaveImage() {
    msCtrlrDiscardSaveImage(GetMemoryStick());
}

void SocPXA::BeforeStateReplacement() {
    deviceFenceInput(dev, true);
    ++irReplacementDepth;
    deviceBeginBluetoothCheckpoint(dev);
    if(fastAudio) {fastAudio->BeforeGuestReplacement();RestoreFastAudioRoute();}
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartSuspendExternal(uart);
}

void SocPXA::StateReplacementRefused(const std::function<void()>& restore) {
    // The UART checkpoint keeps the resumed clients through the reload. It ends without
    // a UART kick, so scheduler phases stay as saved.
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) {
            pxaUartResumeExternal(uart, true);
            pxaUartBeginCheckpoint(uart);
        }
    restore();
    if(fastAudio) {fastAudio->GuestReplacementFinished();RestoreFastAudioRoute();}
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartEndCheckpoint(uart, false);
    if (irReplacementDepth) --irReplacementDepth;
    deviceEndBluetoothCheckpoint(dev,PowerSleeping());
    deviceFenceInput(dev, false);
    RefreshIrMode(this);
}

void SocPXA::StateReplaced(StateReplacement replacement) {
    displacedPalmSdioWifi.reset();
    if (!RestoringCheckpoint()) {
        if (SpitzRemoteInserted()) headphones = false;
        if (spitzOhci) {
            if (replacement == StateReplacement::load) SetSpitzUsbDrive({});
            spitzOhci->MediaStateReplaced();
        }
        if (palmSdioWifi) palmSdioWifi->DropHost();
        // Connecting the CF card to the host network is a live diagnostic choice.
        spitzCfRouter.reset();
        if (auto* socket = deviceSpitzPcmcia(dev)) spitzPcmciaWifiNetworkAvailable(socket, false);
        if (checkpointFenceDepth) microphoneInvalidatePending = true;
        else { deviceDisarmInput(dev); microphoneInvalidatePending = false; }
    }
    deviceFenceInput(dev, false);
    if (irReplacementDepth) --irReplacementDepth;
    deviceEndBluetoothCheckpoint(dev,PowerSleeping());
    if (!RestoringCheckpoint()) deviceBluetoothStateReplaced(dev);
    if(fastAudio) {fastAudio->GuestReplacementFinished();RestoreFastAudioRoute();}
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartResumeExternal(uart, false);
    // A checkpoint restore for a read (database list, export) puts back the state from
    // just before; the USB host was paused meanwhile and carries on.
    if (usbHostHooks.replaced && !RestoringCheckpoint()) usbHostHooks.replaced(usbHostHooks.context);
    if (irHostHooks.replaced && !RestoringCheckpoint()) irHostHooks.replaced(irHostHooks.context);
    if (serialHostHooks.replaced && !RestoringCheckpoint()) serialHostHooks.replaced(serialHostHooks.context);
}

void SocPXA::BeginSerialCheckpoint() {
    deviceBeginBluetoothCheckpoint(dev);
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartBeginCheckpoint(uart);
    ++usbHostPaused;
}
void SocPXA::EndSerialCheckpoint() {
    for (auto* uart : {ffUart, stUart, btUart, hwUart})
        if (uart) pxaUartEndCheckpoint(uart, false);
    if (usbHostPaused) --usbHostPaused;
    deviceEndBluetoothCheckpoint(dev,PowerSleeping());
    serialResumePending = true;
    if (spitzOhci && !UsbHostIoPaused() && spitzOhci->Wake() != UINT64_MAX) KickUsbHost();
    if (!usbHostPaused && PowerSleeping() && irHostHooks.replaced)
        irHostHooks.replaced(irHostHooks.context);
    if (!usbHostPaused && PowerSleeping() && serialHostHooks.replaced)
        serialHostHooks.replaced(serialHostHooks.context);
    RefreshIrMode(this);
}

uint64_t SocPXA::CoreHz() const { return pxaPwrClkCoreHz(pwrClk); }

uint64_t SocPXA::Run(uint64_t maxCycles, uint64_t cyclesPerSecond) {
    // Releasing a host guard does not alter the restored guest's scheduler/CPU.
    // Deliver the host notification when execution resumes, including new peer data.
    if (serialResumePending && !usbHostPaused && !PowerSleeping()) {
        serialResumePending = false;
        for (auto* uart : {ffUart, stUart, btUart, hwUart})
            if (uart) pxaUartKick(uart);
    }
    if (palmSdioWifi) {
        palmSdioWifi->Poll(GetTime());
        pxaMmcSdioIrqChanged(mmc);
    }
    if (spitzCfRouter && !UsbHostIoPaused() && GetTime() >= spitzCfPollAt) {
        const uint64_t now = GetTime();
        spitzCfPollAt = now + 1_msec;
        spitzCfRouter->Poll(now);
        auto* socket = deviceSpitzPcmcia(dev);
        auto receive = spitzPcmciaWifiInserted(socket) ? spitzPcmciaWifiReceive : spitzPcmciaEthernetReceive;
        std::vector<uint8_t> frame;
        for (unsigned i = 0; i < 64 && spitzCfRouter->Receive(frame); ++i) {
            if (receive(socket, frame.data(), frame.size())) ++spitzCfRx;
        }
    }
    return SocGeneric<SocPXA>::Run(maxCycles, cyclesPerSecond);
}

void SocPXA::CycleBatch0() {
    pxaDmaPeriodic(dma);
    pxaUartProcess(ffUart);
    if (hwUart) pxaUartProcess(hwUart);
    pxaUartProcess(stUart);
    pxaUartProcess(btUart);
    for (int i = 0; i < 3; i++) {
        if (ssp[i]) pxaSspPeriodic(ssp[i]);
    }
    devicePeriodic(dev, DEVICE_PERIODIC_TIER0);
    if (spitzOhci && !UsbHostIoPaused() && spitzOhci->Wake() <= GetTime())
        spitzOhci->Tick(GetTime());
    if (usbHostHooks.tick && !usbHostPaused &&
        (!usbHostHooks.wake || usbHostHooks.wake(usbHostHooks.context) <= GetTime()))
        usbHostHooks.tick(usbHostHooks.context, GetTime());
    if (gamepad.Attached() && !usbHostPaused) {
        gamepad.Tick(GetTime(), GamepadPortReady());
        SyncGamepadLine();
    }
}

bool SocPXA::Batch0Required() {
    if (!dev) return true;

    if (pxaDmaTaskRequired(dma)) return true;

    for (int i = 0; i < 3; i++) {
        if (ssp[i] && pxaSspTaskRequired(ssp[i])) return true;
    }

    if (deviceTaskRequired(dev, DEVICE_PERIODIC_TIER0)) return true;

    if (pxaUartTaskRequired(ffUart) || pxaUartTaskRequired(stUart) || pxaUartTaskRequired(btUart))
        return true;

    if (hwUart && pxaUartTaskRequired(hwUart)) return true;

    return false;
}

// Batches until AUX_1 runs again: 1 while a peripheral needs it, else as many as the USB
// host can sleep, else 0.
uint32_t SocPXA::Batch0Ticks() {
    if (Batch0Required()) return 1;
    uint64_t wake = usbHostHooks.wake && !usbHostPaused ? usbHostHooks.wake(usbHostHooks.context) : UINT64_MAX;
    if (spitzOhci && !UsbHostIoPaused()) wake = std::min(wake, spitzOhci->Wake());
    if (gamepad.Attached() && !usbHostPaused) wake = std::min(wake, gamepad.Wake(GetTime()));
    if (wake == UINT64_MAX) return 0;
    const uint64_t now = GetTime(), period = 36_sec / 3686400ULL;
    if (wake <= now + period) return 1;
    return uint32_t(std::min<uint64_t>((wake - now + period - 1) / period, UINT32_MAX));
}

void SocPXA::UpdateSchedulePcm() {
    // Preview backpressure pauses the whole guest; keep its codec and DMA clocks together.
    scheduler->ScheduleTask(SCHEDULER_TASK_PCM,
                            1_sec / (pcmEnabled || fastAudioRouted ? PCM_HZ_ENABLED : PCM_HZ_DISABLED),
                            (pcmSuspended && !fastAudioRouted) ? 0 : 1);
}

void SocPXA::RescheduleCB(void *ctx, uint32_t task) {
    auto *self = reinterpret_cast<SocPXA *>(ctx);

    switch (task) {
        case RESCHEDULE_TASK_DEVICE_TIER0:
        case RESCHEDULE_TASK_SSP:
        case RESCHEDULE_TASK_UART:
        case RESCHEDULE_TASK_DMA:
            self->scheduler->RescheduleTask(SCHEDULER_TASK_AUX_1, 1);
            cpuSetSlowPath(self->cpu, SLOW_PATH_REASON_RESCHEDULE);
            break;
    }
}

// OS timer ticks elapsed in this batch with that many cycles in progress.
uint32_t SocPXA::TimerElapsedAt(uint32_t cycles) const {
    if (PowerSleeping() && sleeping) return 0;
    const uint64_t extra = scheduler->ElapsedNsec(cycles, runningCyclesPerSecond);
    return scheduler->ElapsedTicks(SCHEDULER_TASK_TIMER, extra);
}
uint32_t SocPXA::TimerElapsedCB(void* ctx) {
    auto* self = static_cast<SocPXA*>(ctx);
    return self->TimerElapsedAt(cpuCyclesInProgress(self->cpu));
}
// The Fast delay skip's look at OSCR (cpuSetDelayTimer).
bool SocPXA::OscrPeekCB(void* ctx, uint32_t cycles, uint32_t* oscr) {
    auto* self = static_cast<SocPXA*>(ctx);
    return pxaTimrPeek(self->tmr, self->TimerElapsedAt(cycles), oscr);
}
// The Fast poll skip's look at a GPIO level register (cpuSetPollPeek).
bool SocPXA::GpioPeekCB(void* ctx, uint32_t pa, uint32_t* value) {
    return pxaGpioPeekLevel(static_cast<SocPXA*>(ctx)->gpio, pa, value);
}
// The Fast skip's look at the SL-C3000 VSYNC wait (cpuSetVsyncWait). ICPR changes only at scheduler
// events; VSYNC, OSCR and the timer matches go by the time a read happens, each later read no likelier to
// stay, so the span is the first cycle count at which one of them would leave.
uint32_t SocPXA::SpitzVsyncWaitCB(void* ctx, uint32_t cycles, bool high, uint32_t mask, uint32_t limit) {
    auto* self = static_cast<SocPXA*>(ctx);
    if (pxaIcPeekPending(self->ic) & mask) return 0;
    const auto nsAt = [&](uint32_t c) {
        return self->GetTime() + self->scheduler->ElapsedNsec(c, self->runningCyclesPerSecond);
    };
    const uint64_t start = nsAt(cycles);
    uint64_t edge;
    if (!pxaLcdSpitzVsyncSpan(self->lcd, start, pxaPwrClkLcdHz(self->pwrClk), high, &edge)) return 0;
    const uint32_t match0 = pxaTimrPeekMatch0(self->tmr);
    uint32_t first;
    if (!pxaTimrPeek(self->tmr, self->TimerElapsedAt(cycles), &first) || first >= match0) return 0;
    const auto stays = [&](uint32_t c) {
        uint32_t oscr;
        return nsAt(cycles + c) < start + edge && pxaTimrPeek(self->tmr, self->TimerElapsedAt(cycles + c), &oscr) &&
               oscr >= first && oscr < match0;
    };
    if (stays(limit)) return limit;
    // Below lo stays, hi leaves.
    uint32_t lo = 1, hi = limit;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (stays(mid)) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
void SocPXA::TimerRescheduleCB(void* ctx) {
    auto* self = static_cast<SocPXA*>(ctx);
    self->scheduler->RescheduleTask(SCHEDULER_TASK_TIMER, pxaTimrNextBatch(self->tmr));
    cpuSetSlowPath(self->cpu, SLOW_PATH_REASON_RESCHEDULE);
}

uint64_t SocPXA::GetTimeCB(void *ctx) {
    return reinterpret_cast<SocPXA *>(ctx)->scheduler->GetTime();
}

template void SocGeneric<SocPXA>::Save<Savestate<ChunkType>>(Savestate<ChunkType> &savestate);
template void SocGeneric<SocPXA>::Save<SavestateProbe<ChunkType>>(
    SavestateProbe<ChunkType> &savestate);
// Out of line for tests that pump input directly; the core may inline its only call.
template void SocGeneric<SocPXA>::PumpEventQueues();

// TX's IPL copies the OS from NAND into this RAM window. Enable the existing
// signature-based PACE bridge before the guest enters its 68K application loop.
// Never patch the IPL, NAND, or an image whose active mappings do not match.
bool SocPXA::PrepareM68kSupport() {
    if (GetDeviceType() == deviceTypeTG50)
        return pacePatchInitTg50(pacePatch, ROM_BASE, romGetData(rom), romGetPeepholeBuffer(rom), romGetSize(rom));
    if (GetDeviceType() != DeviceType5::deviceTypeTX) return IsPacePatched();

    constexpr uint32_t virtualBase = 0x20000000;
    constexpr uint32_t physicalOffset = 0x00200000;
    constexpr uint32_t imageSize = 0x01000000;
    ArmMmu* mmu = cpuGetMMU(cpu);
    if (!mmuIsOn(mmu) || ramSize < physicalOffset + imageSize) return false;

    // A guest-initiated reset can reload the original interpreter over our patch.
    // Do not advertise a stale bridge after that reload.
    if (IsPacePatched()) {
        const uint32_t offset = pacePatch->enterPace - virtualBase;
        const auto mapping = mmuTranslate(mmu, pacePatch->enterPace, true, false);
        if (!MMU_TRANSLATE_RESULT_OK(mapping) ||
            MMU_TRANSLATE_RESULT_PA(mapping) != RAM_BASE + physicalOffset + offset)
            return false;
        if (offset <= imageSize - 12) {
            const auto* entry = reinterpret_cast<const uint32_t*>(
                bufferMemory.buffer + physicalOffset + offset);
            if (entry[0] == INSTR_PACE_ENTER && entry[1] == INSTR_PACE_RESUME &&
                entry[2] == INSTR_PACE_RETURN_FROM_CALLOUT)
                return true;
        }
        *pacePatch = {};
    }

    for (uint32_t offset = 0; offset < imageSize; offset += 1024) {
        const auto mapping = mmuTranslate(mmu, virtualBase + offset, true, false);
        if (!MMU_TRANSLATE_RESULT_OK(mapping) ||
            MMU_TRANSLATE_RESULT_PA(mapping) != RAM_BASE + physicalOffset + offset)
            return false;
    }

    pacePatchInit(pacePatch, virtualBase, bufferMemory.buffer + physicalOffset, imageSize);
    if (!IsPacePatched()) return false;

    memoryBufferMarkRangeDirty(&bufferMemory, physicalOffset, imageSize);
    cpuInvalidateCodeCache(cpu);
    return true;
}


// Read from the RAM window itself, since the patch record is cleared on load and on an OS reload
// while the hooks may still be there. One pass over 16 MiB, at save only.
bool SocPXA::PaceHooksInRam() {
    constexpr uint32_t physicalOffset = 0x00200000;
    constexpr uint32_t imageSize = 0x01000000;
    if (GetDeviceType() != DeviceType5::deviceTypeTX || ramSize < physicalOffset + imageSize) return false;
    const uint8_t* image = bufferMemory.buffer + physicalOffset;
    for (uint32_t offset = 0; offset < imageSize; offset += 4) {
        uint32_t word;
        memcpy(&word, image + offset, sizeof(word));
        if (word == INSTR_PACE_DISPATCH) return true;
    }
    return false;
}

bool SocPXA::EnableFastAudio() {
    const auto type=GetDeviceType();
    if ((type != DeviceType5::deviceTypeTX && type != DeviceType5::deviceTypeE2 &&
         type != DeviceType5::deviceTypeZire72 && type != DeviceType5::deviceTypeFrankenE2) || fastAudio) return false;
    auto start=type==deviceTypeFrankenE2?FastAudio::E3Start:
        type==deviceTypeZire72?FastAudio::Zire72Start:FastAudio::ArmStartSignature{};
    const auto rom=GetRomData();
    const auto* variant=RomInfo5(rom.data,rom.size).GetFirmwareVariant();
    if(variant && variant->deviceType==type && variant->fastAudioArmStartEntry)
        start={variant->fastAudioArmStartEntry,variant->fastAudioArmStartCall,variant->fastAudioArmStartBranch};
    fastAudio = std::make_unique<FastAudio>([this](uint32_t addr, void* data, unsigned size) {
        return cpuInspectRead(cpu,addr,data,size);
    }, deviceProfileIsE2Board5(type) ? FastAudio::Driver::e2 : type==deviceTypeZire72 ? FastAudio::Driver::zire72 : FastAudio::Driver::tx,start);
    fastAudio->SetQueue(audioQueue);
    // ARM Sound Managers preview at the HAL write only.
    const bool early=!start.entry;
    fastAudio->SetEarlyPlayback(early);
    if(PowerSleeping())fastAudio->Sleep();
    auto observer=[](ArmCpu* cpu,void* context,uint32_t pc,uint32_t from) {
        auto* self=static_cast<SocPXA*>(context);
        if(self->GetCpu()==cpu && self->fastAudio)
            {self->fastAudio->EarlyTransition(cpuGetRegisters(cpu),pc,from,self->GetTime(),self->pcmEnabled);
            self->fastAudio->ValidateEarly(self->GetTime());self->UpdateFastAudioRoute();}
    };
    const bool e2=type==deviceTypeE2;
    if(early)cpuSetEarlyAudioHook(cpu,observer,this,e2?0x20072c7c:0x20057cd4,e2?0x200665c0:0x2004b618);
    auto hook = [](void* ctx, uint32_t trap, uint32_t* regs) {
        auto soc = static_cast<SocPXA*>(ctx);
        if(trap==0x4324)soc->fastAudio->ControlHead(regs,soc->GetTime(),patchDispatchCanTrackTail(soc->patchDispatch));
        const bool suppress=soc->fastAudio->ObserveHal(trap,regs,soc->GetTime());
        soc->fastAudio->ValidateEarly(soc->GetTime());
        soc->fastAudio->Handle(trap,regs,soc->GetTime(),soc->pcmEnabled,suppress);
        soc->fastAudio->TryEarly(soc->GetTime(),soc->pcmEnabled);
        soc->UpdateFastAudioRoute();
        return true;
    };
    auto tail=[](void* ctx,uint32_t,const uint32_t* before,uint32_t* regs) {
        auto* soc=static_cast<SocPXA*>(ctx);
        soc->fastAudio->ControlTail(before,regs,soc->GetTime());
        soc->fastAudio->TryEarly(soc->GetTime(),soc->pcmEnabled);
        soc->UpdateFastAudioRoute();
    };
    for (auto trap : {0x4314u,0x4318u,0x4320u})
        patchDispatchAddPatch(patchDispatch,trap,hook,nullptr,this);
    patchDispatchAddPatch(patchDispatch,0x4324,hook,tail,this);
    return true;
}
void SocPXA::SetFastAudioPeriod(uint32_t frames) {
    if (fastAudio) fastAudio->SetPeriod(frames);
}

void SocPXA::NotifyFastAudioUnderrun() {
    if (!fastAudio) return;
    fastAudio->NotifyUnderrun(GetTime());
    UpdateFastAudioRoute();
}

void SocPXA::UpdateFastAudioRoute() {
    const bool bypass = fastAudio && fastAudio->Bypass();
    if (bypass == fastAudioRouted) return;
    fastAudioRouted = bypass;
    OnSetAudioQueue(audioQueue);
    UpdateSchedulePcm();
    cpuSetSlowPath(cpu,SLOW_PATH_REASON_RESCHEDULE);
}

void SocPXA::RefreshIrMode(void* context) {
    auto& soc=*static_cast<SocPXA*>(context);
    if (soc.dev) deviceBluetoothPinsChanged(soc.dev);
    if (!soc.usbHostPaused && !soc.irReplacementDepth && soc.irHostHooks.modeChanged)
        soc.irHostHooks.modeChanged(soc.irHostHooks.context);
    if (!soc.usbHostPaused && !soc.irReplacementDepth && soc.serialHostHooks.modeChanged)
        soc.serialHostHooks.modeChanged(soc.serialHostHooks.context);
}

void SocPXA::RefreshIrConfiguration(void* context) {
    RefreshIrMode(context);
    auto& soc=*static_cast<SocPXA*>(context);
    if (soc.restoringPowerState || soc.irReplacementDepth) return;
    if (deviceTypeIsZaurus5(soc.GetDeviceType()) && soc.irHostHooks.pending && soc.IrPowerEnabled())
        pxaUartKick(soc.irUart);
    if (soc.GetDeviceType() == deviceTypeTG50 && soc.irKeyboard.Pending() && soc.IrPowerEnabled())
        RescheduleCB(&soc,RESCHEDULE_TASK_UART);
}

bool SocPXA::IrPowerEnabled() {
    // Active-high transceiver shutdown: Linux palmte2.h, mach/palmtx.h, palmz72.h.
    // An input/alternate-function pin has not explicitly powered this link on.
    const auto type=GetDeviceType();
    if (type == deviceTypeTG50) return deviceTg50IrPowerEnabled(dev);
    if (deviceTypeIsZaurus5(type)) {
        constexpr uint32_t stUartClock = 1u << 5;
        return !PowerSleeping() && (pxaPwrClkClockMask(pwrClk) & stUartClock) && deviceSpitzIrPowerEnabled(dev);
    }
    // The Zire 31 Serial driver enables sir0 by clearing GPIO57.
    const unsigned shutdown = type == deviceTypeZire31 ? 57 : type == deviceTypeZire72 ? 49 : type == deviceTypeTX ? 40 : 48;
    return pxaGpioGetState(gpio, shutdown) == PxaGpioStateLow;
}

bool SocPXA::SerialEnabled() {
    // Original Sony wired driver selects ISR0 and drives the GPIO27 mux high.
    return GetDeviceType()==deviceTypeTG50 && !HostIoPaused() && !irReplacementDepth &&
        !PowerSleeping() && !irKeyboard.Attached() && !irKeyboard.Pending() && pxaUartPlainEnabled(ffUart) &&
        pxaGpioGetState(gpio,27)==PxaGpioStateHigh;
}
SerialHostRoute SocPXA::GetSerialRoute() {
    if (GetDeviceType()!=deviceTypeTG50) return {};
    return {this,[](void* p,const SerialHostHooks* h){return static_cast<SocPXA*>(p)->SetSerialHostHooks(h);},
        [](void* p){return static_cast<SocPXA*>(p)->SerialEnabled();},
        [](void* p){auto* s=static_cast<SocPXA*>(p);return s->HostIoPaused() || s->irReplacementDepth!=0 || s->PowerSleeping();},
        [](void* p){auto* s=static_cast<SocPXA*>(p);return !s->KeyboardAttached() && !s->irKeyboard.Pending() && !s->IrHostAttached() && !s->gamepad.Attached();}};
}
bool SocPXA::SetSerialHostHooks(const SerialHostHooks* hooks) {
    // The game controller holds the line until it's detached.
    if (serialHostHooks.context == this) return false;
    if (hooks && (GetDeviceType()!=deviceTypeTG50 || !hooks->context || !hooks->read || !hooks->write ||
        !hooks->pending || !hooks->replaced || !hooks->modeChanged || serialHostHooks.context ||
        irHostHooks.context || irKeyboard.Attached() || irKeyboard.Pending() || !pxaUartIrState(ffUart).idle)) return false;
    serialHostHooks=hooks?*hooks:SerialHostHooks{};
    return true;
}

bool SocPXA::GamepadSupported() const { return const_cast<SocPXA*>(this)->GetDeviceType() == deviceTypeTG50; }

bool SocPXA::GamepadPortReady() { return SerialEnabled() && pxaUartReceiverEnabled(ffUart); }

void SocPXA::SyncGamepadLine() {
    // GPIO3 is the connector's HotSync line, active low, held high with nothing on it.
    const bool low = gamepad.LineLow();
    if (low == gamepadLineLow) return;
    gamepadLineLow = low;
    pxaGpioSetState(gpio, 3, !low);
}

void SocPXA::InstallGamepadHooks() {
    serialHostHooks = {this,
        [](void* p) -> uint_fast16_t { auto* s = static_cast<SocPXA*>(p); return s->gamepad.Read(s->GetTime()); },
        // Runs inside the UART batch, which keeps going while Pending() holds.
        [](uint_fast16_t value, void* p) { auto* s = static_cast<SocPXA*>(p); s->gamepad.Write(uint8_t(value), s->GetTime()); },
        [](void* p) { return static_cast<SocPXA*>(p)->gamepad.Pending(); },
        [](void* p) {
            // Sleep: the ROM's driver drops the pad on 'slp!', so it identifies again on its next press.
            auto* s = static_cast<SocPXA*>(p);
            if (s->PowerSleeping()) { s->gamepad.Forget(); s->SyncGamepadLine(); }
        },
        // The pad polls the port while it waits on it (ClieGamepad::Wake), so a mode change needs nothing.
        [](void*) {}};
}

// Host serial, infrared, the infrared keyboard or the USB cable has the connector's line.
bool SocPXA::GamepadConnectorBusy() const {
    return serialHostHooks.context || irHostHooks.context || irKeyboard.Attached() || irKeyboard.Pending() ||
           deviceTg50UsbCableAttached(dev);
}

bool SocPXA::AttachGamepad(bool attach, bool identify) {
    if (!GamepadSupported()) return false;
    if (!attach) {
        if (!gamepad.Attached()) return true;
        // Unplugged: bytes on the way are lost and the driver keeps a held key until its 30 s drop.
        gamepad.Detach();
        SyncGamepadLine();
        serialHostHooks = {};
        deviceTg50SetConnectorEmpty(dev);
        return true;
    }
    if (gamepad.Attached()) return true;
    if (GamepadConnectorBusy()) return false;
    // AUX about 78 mV (code 0x7f, >> 4 = 7): SonySys's serial-ID accessory class 0x200. The real
    // resistor isn't known; this class gets no 'A' prompt, which the pad ignores anyway.
    deviceTg50SetAccessoryAux(dev, 78);
    InstallGamepadHooks();
    gamepad.Attach(GetTime(), identify);
    SyncGamepadLine();
    RescheduleCB(this, RESCHEDULE_TASK_UART);
    return true;
}

std::string SocPXA::GamepadState() const {
    if (!GamepadSupported()) return "unavailable";
    if (!gamepad.Attached()) return GamepadConnectorBusy() ? "detached busy" : "detached";
    static const char* phases[] = {"waiting", "plugging", "identifying", "identified"};
    return std::string("attached ") + phases[int(gamepad.GetPhase())] + (gamepad.HoldOn() ? " hold" : "") +
           " ids=" + std::to_string(gamepad.IdsSent()) + " replies=" + std::to_string(gamepad.Replies()) +
           " sent=" + std::to_string(gamepad.BytesSent());
}

// Not while a byte is still going out. A received byte the guest hasn't read yet stays the
// guest's, whoever owns the line next.
bool SocPXA::SetIrHostHooks(const IrHostHooks* hooks) {
    if (hooks) {
        const auto* profile = deviceProfile5(GetDeviceType());
        if (!hooks->context || !hooks->read || !hooks->write || !hooks->pending || !hooks->replaced ||
            !profile || !profile->capabilities.infrared ||
            irHostHooks.context || serialHostHooks.context || irKeyboard.Attached() || irKeyboard.Pending() ||
            pxaUartIrState(irUart).sending) return false;
    }
    irHostHooks = hooks ? *hooks : IrHostHooks{};
    return true;
}

void SocPXA::AttachKeyboard(bool value) {
    if (value && (IrHostAttached() || serialHostHooks.context)) return;
    if (GetDeviceType()!=DeviceType5::deviceTypeTX && !deviceProfileIsE2Board5(GetDeviceType()) &&
        GetDeviceType()!=DeviceType5::deviceTypeZire72 && GetDeviceType()!=deviceTypeZire31 &&
        GetDeviceType()!=deviceTypeTG50) return;
    irKeyboard.Attach(value);
    RescheduleCB(this,RESCHEDULE_TASK_UART);
}
bool SocPXA::KeyboardKey(uint8_t code,bool down) {
    const bool accepted=(GetDeviceType()==DeviceType5::deviceTypeTX || deviceProfileIsE2Board5(GetDeviceType()) ||
                         GetDeviceType()==DeviceType5::deviceTypeZire72 || GetDeviceType()==deviceTypeZire31 ||
                         GetDeviceType()==deviceTypeTG50) &&
        (!down || (pxaUartIrReceiveEnabled(irUart) &&
                   (GetDeviceType()!=deviceTypeTG50 || IrPowerEnabled()))) && irKeyboard.Key(code,down);
    if (accepted) RescheduleCB(this,RESCHEDULE_TASK_UART);
    return accepted;
}
void SocPXA::ReleaseKeyboard() {
    irKeyboard.ReleaseAll();
    if (irKeyboard.Pending()) RescheduleCB(this,RESCHEDULE_TASK_UART);
}

bool SocPXA::SetBluetooth(const std::string& path,std::string& error) {return deviceSetBluetooth(dev,path,error);}
std::string SocPXA::BluetoothState() {return deviceBluetoothState(dev);}
SocPXA::~SocPXA() {
    cpuDropJit(cpu);
    EjectPalmWifi();
    checkpointLifetime.reset();
    deviceStopBluetooth(dev);
    cpuSetEarlyAudioHook(cpu,nullptr,nullptr,0,0);
    deviceDestroy(dev);
}

void SocPXA::RestoreFastAudioRoute() {
    fastAudioRouted=fastAudio && fastAudio->Bypass();
    OnSetAudioQueue(audioQueue);
}

bool SocPXA::UsbBoardListening() { return GetDeviceType() != deviceTypeTG50 || deviceTg50UsbListening(dev); }

void SocPXA::RefreshTransportPins(void* context) {
    auto& soc = *static_cast<SocPXA*>(context);
    RefreshIrConfiguration(context);
    if (!soc.usbHostPaused && !soc.irReplacementDepth && soc.usbHostHooks.pinsChanged)
        soc.usbHostHooks.pinsChanged(soc.usbHostHooks.context);
}

MemoryStickController* SocPXA::GetMemoryStick(){return deviceMemoryStick(dev);}

void SocPXA::SetAudioOutputFenced(bool fenced) {
    if (!backgroundPanel || audioOutputFenced == fenced) return;
    audioOutputFenced = fenced;
    RestoreFastAudioRoute();
}

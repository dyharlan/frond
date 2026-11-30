//(c) uARM project    https://github.com/uARM-Palm/uARM    uARM@dmitry.gr

#include "pxa_GPIO.h"

#include <cstdlib>
#include <cstring>

#include "cputil.h"
#include "mem.h"
#include "pxa_IC.h"
#include "savestate/savestateAll.h"

#define PXA_GPIO_BASE 0x40E00000UL
#define PXA_GPIO_SIZE 0x00001000UL

#define SAVESTATE_VERSION 1

struct PxaGpio {
    struct PxaIc *ic;
    uint8_t socRev, nGpios;

    uint32_t latches[4];    // what pxa wants to be outputting
    uint32_t inputs[4];     // what pxa is receiving	[only set by the pxaGpioSetState() API]
    uint32_t levels[4];     // what pxa sees (it differs from above for IN pins)
    uint32_t dirs[4];       // 1 = output
    uint32_t riseDet[4];    // 1 = rise detect
    uint32_t fallDet[4];    // 1 = fall detect
    uint32_t detStatus[4];  // 1 = detect happened
    uint32_t AFRs[8];  // 1, 2, 3 = alt funcs. sometimes 1 is gpio and 0 is alt func (pxa 26x only)

    GpioChangedNotifF notifF[121];
    void *notifD[121];

    void (*configurationObserver)(void*);void* configurationContext;
    void (*peripheralObserver)(void*);
    void* peripheralContext;
    GpioDirsChangedF dirNotifF;
    void *dirNotifD;

    GpioChangedNotifF inputObserver;
    void* inputObserverContext;
    bool (*polledInputRead)(void*);
    void* polledInputContext;
    unsigned polledInputPin;
    // A pin a peripheral drives through its alternate function (Spitz VSYNC on L_FCLK), read whatever its direction.
    bool (*drivenRead)(void*);
    void* drivenContext;
    unsigned drivenPin;
    bool holdOutputs;
    uint32_t heldDirs[4], heldLatches[4];

    template <typename T>
    void DoSaveLoad(T &chunkHelper, uint32_t version) {
        chunkHelper.DoBuffer32(latches, sizeof(latches) >> 2)
            .DoBuffer32(inputs, sizeof(inputs) >> 2)
            .DoBuffer32(levels, sizeof(levels) >> 2)
            .DoBuffer32(dirs, sizeof(dirs) >> 2)
            .DoBuffer32(riseDet, sizeof(riseDet) >> 2)
            .DoBuffer32(fallDet, sizeof(fallDet) >> 2)
            .DoBuffer32(detStatus, sizeof(detStatus) >> 2)
            .DoBuffer32(AFRs, sizeof(AFRs) >> 2);
        if (version >= 1)
            chunkHelper.DoBool(holdOutputs).DoBuffer32(heldDirs, 4).DoBuffer32(heldLatches, 4);
    }
};

static uint32_t pxaGpioPrvReadLevels(const PxaGpio* gpio, unsigned bank) {
    uint32_t levels = gpio->levels[bank];
    // The driven pin only shows in reads: the kernel polls it, so it never reaches levels or raises edges.
    if (gpio->drivenRead && gpio->drivenPin / 32 == bank) {
        const uint32_t bit = 1u << (gpio->drivenPin % 32);
        levels = gpio->drivenRead(gpio->drivenContext) ? levels | bit : levels & ~bit;
    }
    if (!gpio->polledInputRead || gpio->polledInputPin / 32 != bank) return levels;
    const uint32_t bit = 1u << (gpio->polledInputPin % 32);
    const auto* dirs = gpio->holdOutputs ? gpio->heldDirs : gpio->dirs;
    if (dirs[bank] & bit) return levels;
    return gpio->polledInputRead(gpio->polledInputContext) ? levels | bit : levels & ~bit;
}

static void pxaGpioPrvRecalcValues(struct PxaGpio *gpio, uint_fast8_t which) {
    uint32_t val, newVal, oldVal = gpio->levels[which], t;

    if (which >= 4) {
        fprintf(stderr, "gpio overflow. halt\n");
        uarmAbort();
    }

    val = gpio->holdOutputs ? gpio->heldDirs[which] : gpio->dirs[which];
    const uint32_t latch = gpio->holdOutputs ? gpio->heldLatches[which] : gpio->latches[which];
    newVal = (latch & val) | (gpio->inputs[which] & (~val));

    // -- even AFRs read input value
    /*
    val = 3;
    bit = 1;
    for (i = 0; i < 16; i++, val <<= 2, bit <<= 1) {
            if (gpio->AFRs[(which << 1) + 0] & val)
                    newVal &=~ bit;	//all AFRs read as zero to CPU
    }

    val = 3;
    for (i = 16; i < 32; i++, val <<= 2, bit <<= 1) {

            if (gpio->socRev != 1 || which != 2 || i < 86 - 32) {

                    if (gpio->AFRs[(which << 1) + 1] & val)
                            newVal &=~ bit;	//all AFRs read as zero to CPU
            }
            else {

                    uint32_t valLoBit = val &~ (val << 1);

                    if ((gpio->AFRs[(which << 1) + 1] & val) == valLoBit)
                            newVal &=~ bit;	//all AFRs read as zero to CPU
            }
    }
    */

    gpio->levels[which] = newVal;

    if (newVal != oldVal) {
        uint32_t wentHi = newVal & ~oldVal;
        uint32_t wentLo = oldVal & ~newVal;

        gpio->detStatus[which] |= (wentHi & gpio->riseDet[which]) | (wentLo & gpio->fallDet[which]);
    }

    // A callback can change an input on this bank. Commit the strobe and its edges first.
    t = newVal ^ oldVal;
    while (t) {
        uint32_t bit = 31 - __builtin_clz(t), num = 32 * which + bit;

        t &= ~(1 << bit);

        if (gpio->notifF[num])
            gpio->notifF[num](gpio->notifD[num], num, !!(oldVal & (1 << bit)),
                              !!(newVal & (1 << bit)));
    }
}

static void pxaGpioPrvRecalcIntrs(struct PxaGpio *gpio) {
    pxaIcInt(gpio->ic, PXA_I_GPIO_all,
             gpio->detStatus[3] || gpio->detStatus[2] || gpio->detStatus[1] ||
                 (gpio->detStatus[0] & ~3));
    pxaIcInt(gpio->ic, PXA_I_GPIO_1, (gpio->detStatus[0] & 2) != 0);
    pxaIcInt(gpio->ic, PXA_I_GPIO_0, (gpio->detStatus[0] & 1) != 0);
}

static bool pxaGpioPrvMemAccessF(void *userData, uint32_t pa, uint_fast8_t size, bool write,
                                 void *buf) {
    struct PxaGpio *gpio = (struct PxaGpio *)userData;
    uint32_t val = 0, paOfst = pa & 3;
    bool dirsChanged = false;

    pa = (pa - PXA_GPIO_BASE) >> 2;

    if (write) {
        if (size != 4) {
            fprintf(stderr, "%s: Unexpected %s of %u bytes to 0x%08lx\n", __func__,
                    write ? "write" : "read", size, (unsigned long)pa);
            return false;  // we do not support non-word accesses
        }

        val = *(uint32_t *)buf;

        switch (pa) {
            case 64:
                pa -= 61;  // make the math work
                // fallthrough
            case 0:
            case 1:
            case 2:

                break;

            case 67:
                pa -= 61;  // make the math work
                // fallthrough
            case 3:
            case 4:
            case 5:
                pa -= 3;
                gpio->dirs[pa] = val;
                dirsChanged = true;
                goto recalc;

            case 70:
                pa -= 61;  // make the math work
                // fallthrough
            case 6:
            case 7:
            case 8:
                pa -= 6;
                gpio->latches[pa] |= val;
                goto recalc;

            case 73:
                pa -= 61;  // make the math work
                // fallthrough
            case 9:
            case 10:
            case 11:
                pa -= 9;
                gpio->latches[pa] &= ~val;
                goto recalc;

            case 76:
                pa -= 61;  // make the math work
                // fallthrough
            case 12:
            case 13:
            case 14:
                pa -= 12;
                gpio->riseDet[pa] = val;
                break;

            case 79:
                pa -= 61;  // make the math work
                // fallthrough
            case 15:
            case 16:
            case 17:
                pa -= 15;
                gpio->fallDet[pa] = val;
                break;

            case 82:
                pa -= 61;  // make the math work
                // fallthrough
            case 18:
            case 19:
            case 20:
                pa -= 18;
                gpio->detStatus[pa] &= ~val;
                goto trigger_intrs;

            case 21:
            case 22:
            case 23:
            case 24:
            case 25:
            case 26:
            case 27:
            case 29:
                pa -= 21;
                gpio->AFRs[pa] = val;
                pa /= 2;
                goto recalc;
        }

        goto done;

    recalc:
        pxaGpioPrvRecalcValues(gpio, pa);
        if (dirsChanged && gpio->dirNotifF) gpio->dirNotifF(gpio->dirNotifD);

    trigger_intrs:
        pxaGpioPrvRecalcIntrs(gpio);
    } else {
        switch (pa) {
            case 64:
                pa -= 61;  // make the math work
                // fallthrough
            case 0:
            case 1:
            case 2:
                val = pxaGpioPrvReadLevels(gpio, pa);
                break;

            case 67:
                pa -= 61;  // make the math work
                // fallthrough
            case 3:
            case 4:
            case 5:
                val = gpio->dirs[pa - 3];
                break;

            case 70:
            case 73:
                pa -= 61;  // make the math work
                // fallthrough
            case 6:
            case 7:
            case 8:
            case 9:
            case 10:
            case 11:
                val = 0;
                break;

            case 76:
                pa -= 61;  // make the math work
                // fallthrough
            case 12:
            case 13:
            case 14:
                val = gpio->riseDet[pa - 12];
                break;

            case 79:
                pa -= 61;  // make the math work
                // fallthrough
            case 15:
            case 16:
            case 17:
                val = gpio->fallDet[pa - 15];
                break;

            case 82:
                pa -= 61;  // make the math work
                // fallthrough
            case 18:
            case 19:
            case 20:
                val = gpio->detStatus[pa - 18];
                break;

            case 21:
            case 22:
            case 23:
            case 24:
            case 25:
            case 26:
            case 27:
            case 28:
                val = gpio->AFRs[pa - 21];
                break;
        }

        // handle weird reads
        val >>= (8 * (paOfst & 3));

        if (size == 4)
            *(uint32_t *)buf = val;
        else if (size == 2)
            *(uint16_t *)buf = val;
        else if (size == 1)
            *(uint8_t *)buf = val;
    }

done:
    if (write && gpio->peripheralObserver) gpio->peripheralObserver(gpio->peripheralContext);
    if (write && gpio->configurationObserver) gpio->configurationObserver(gpio->configurationContext);
    return true;
}

struct PxaGpio *pxaGpioInit(struct ArmMem *physMem, struct PxaIc *ic, uint_fast8_t socRev) {
    struct PxaGpio *gpio = (struct PxaGpio *)malloc(sizeof(*gpio));

    if (!gpio) ERR("cannot alloc GPIO");

    memset(gpio, 0, sizeof(*gpio));
    gpio->ic = ic;

    switch (gpio->socRev = socRev) {
        case 0:
            gpio->nGpios = 85;
            break;
        case 1:
            gpio->nGpios = 90;
            break;
        case 2:
            gpio->nGpios = 121;
            break;
    }

    if (!memRegionAdd(physMem, PXA_GPIO_BASE, PXA_GPIO_SIZE, pxaGpioPrvMemAccessF, gpio))
        ERR("cannot add GPIO to MEM\n");

    return gpio;
}

void pxaGpioSetState(struct PxaGpio *gpio, uint_fast8_t gpioNum, bool on) {
    uint32_t set = gpioNum >> 5;
    uint32_t v = 1UL << (gpioNum & 0x1F);
    uint32_t *p;

    if (gpioNum >= gpio->nGpios) return;

    p = gpio->inputs + set;
    const bool oldLevel = (*p & v) != 0;
    if (on)
        *p |= v;
    else
        *p &= ~v;

    pxaGpioPrvRecalcValues(gpio, set);
    pxaGpioPrvRecalcIntrs(gpio);
    if (oldLevel != on && gpio->inputObserver)
        gpio->inputObserver(gpio->inputObserverContext, gpioNum, oldLevel, on);
}

enum PxaGpioState pxaGpioGetState(struct PxaGpio *gpio, uint_fast8_t gpioNum) {
    uint32_t sSet = gpioNum >> 5;
    uint32_t bSet = gpioNum >> 4;
    uint32_t bShift = ((gpioNum & 0x0F) * 2);
    uint32_t sV = 1UL << (gpioNum & 0x1F);
    uint32_t bV = 3UL << bShift;
    uint_fast8_t afr;

    if (gpioNum >= gpio->nGpios) return PxaGpioStateNoSuchGpio;

    if (gpio->holdOutputs)
        return (gpio->heldDirs[sSet] & sV)
            ? ((gpio->heldLatches[sSet] & sV) ? PxaGpioStateHigh : PxaGpioStateLow)
            : PxaGpioStateHiZ;

    afr = (gpio->AFRs[bSet] & bV) >> bShift;

    if (gpio->socRev == 1 && gpioNum > 85) {  // AFRS work a bit different here

        if (afr != 1) return (enum PxaGpioState)(afr + PxaGpioStateAFR0);
    } else {
        if (afr != 0) return (enum PxaGpioState)(afr + PxaGpioStateAFR0);
    }

    if (gpio->dirs[sSet] & sV)
        return (gpio->latches[sSet] & sV) ? PxaGpioStateHigh : PxaGpioStateLow;

    return PxaGpioStateHiZ;
}

void pxaGpioSetNotif(struct PxaGpio *gpio, uint_fast8_t gpioNum, GpioChangedNotifF notifF,
                     void *userData) {
    if (gpioNum >= gpio->nGpios) return;

    gpio->notifF[gpioNum] = notifF;
    gpio->notifD[gpioNum] = userData;
}

void pxaGpioSetPeripheralObserver(PxaGpio* gpio, void (*notify)(void*), void* context) {
    gpio->peripheralObserver = notify;
    gpio->peripheralContext = context;
}

void pxaGpioSetConfigurationObserver(PxaGpio* gpio,void (*notify)(void*),void* context) {
    gpio->configurationObserver=notify;gpio->configurationContext=context;
}

void pxaGpioSetDirsChangedNotif(struct PxaGpio *gpio, GpioDirsChangedF notifF, void *userData) {
    gpio->dirNotifF = notifF;
    gpio->dirNotifD = userData;
}

void pxaGpioSetInputObserver(PxaGpio* gpio, GpioChangedNotifF callback, void* context) {
    gpio->inputObserver = callback;
    gpio->inputObserverContext = context;
}

bool pxaGpioIsInput(const PxaGpio* gpio, unsigned pin) {
    return pin < gpio->nGpios && !(gpio->dirs[pin / 32] & (1u << (pin % 32)));
}

bool pxaGpioInputLevel(const PxaGpio* gpio, unsigned pin) {
    return pin < gpio->nGpios && (gpio->inputs[pin / 32] & (1u << (pin % 32)));
}

void pxaGpioSetPolledInput(PxaGpio* gpio, unsigned pin, bool (*read)(void*), void* context) {
    if (pin >= gpio->nGpios) return;
    gpio->polledInputRead = read;
    gpio->polledInputContext = context;
    gpio->polledInputPin = pin;
}

void pxaGpioSetDrivenPin(PxaGpio* gpio, unsigned pin, bool (*read)(void*), void* context) {
    if (pin >= gpio->nGpios) return;
    gpio->drivenRead = read;
    gpio->drivenContext = context;
    gpio->drivenPin = pin;
}

bool pxaGpioPeekLevel(const PxaGpio* gpio, uint32_t pa, uint32_t* value) {
    // GPLR0-2 at +0, +4 and +8, and GPLR3 at +0x100.
    const uint32_t at = pa - PXA_GPIO_BASE;
    if (at != 0x100 && (at > 8 || (at & 3))) return false;
    const unsigned bank = at == 0x100 ? 3 : at >> 2;
    if (gpio->polledInputRead && gpio->polledInputPin / 32 == bank) return false;
    // The driven pin follows time, not scheduler events, and a peek gives the whole word, so its bank is refused.
    if (gpio->drivenRead && gpio->drivenPin / 32 == bank) return false;
    *value = gpio->levels[bank];
    return true;
}

bool pxaGpioFallingEdgeEnabled(const PxaGpio* gpio, unsigned pin) {
    return pin < gpio->nGpios && (gpio->fallDet[pin / 32] & (1u << (pin % 32)));
}

unsigned pxaGpioAlternateFunction(const PxaGpio* gpio, unsigned pin) {
    return pin < gpio->nGpios ? (gpio->AFRs[pin / 16] >> (2 * (pin % 16))) & 3 : 0;
}

void pxaGpioHoldSleepOutputs(PxaGpio* gpio, const uint32_t* levels) {
    memcpy(gpio->heldDirs, gpio->dirs, sizeof(gpio->heldDirs));
    memcpy(gpio->heldLatches, levels, sizeof(gpio->heldLatches));
    gpio->holdOutputs = true;
    for (unsigned i = 0; i < 4; ++i) pxaGpioPrvRecalcValues(gpio, i);
    if (gpio->peripheralObserver) gpio->peripheralObserver(gpio->peripheralContext);
}

void pxaGpioReleaseSleepOutputs(PxaGpio* gpio) {
    gpio->holdOutputs = false;
    for (unsigned i = 0; i < 4; ++i) pxaGpioPrvRecalcValues(gpio, i);
    if (gpio->peripheralObserver) gpio->peripheralObserver(gpio->peripheralContext);
    if (gpio->dirNotifF) gpio->dirNotifF(gpio->dirNotifD);
    pxaGpioPrvRecalcIntrs(gpio);
}

void pxaGpioSleepReset(PxaGpio* gpio) {
    // External pin stimuli and the power-manager output hold are not GPIO registers.
    memset(gpio->latches, 0, sizeof(gpio->latches));
    memset(gpio->dirs, 0, sizeof(gpio->dirs));
    memset(gpio->riseDet, 0, sizeof(gpio->riseDet));
    memset(gpio->fallDet, 0, sizeof(gpio->fallDet));
    memset(gpio->detStatus, 0, sizeof(gpio->detStatus));
    memset(gpio->AFRs, 0, sizeof(gpio->AFRs));
    for (unsigned i = 0; i < 4; ++i) pxaGpioPrvRecalcValues(gpio, i);
    if (gpio->peripheralObserver) gpio->peripheralObserver(gpio->peripheralContext);
    pxaGpioPrvRecalcIntrs(gpio);
}

template <typename T>
void pxaGpioSave(struct PxaGpio *gpio, T &savestate) {
    // Version 1 keeps sleep output holds on both PXA25x and PXA27x; version 0 still loads.
    const uint32_t version = SAVESTATE_VERSION;
    auto chunk = savestate.GetChunk(ChunkType::pxaGpio, version);
    if (!chunk) ERR("unable to allocate chunk");

    SaveChunkHelper helper(*chunk);
    gpio->DoSaveLoad(helper, version);
}

template <typename T>
void pxaGpioLoad(struct PxaGpio *gpio, T &loader) {
    uint32_t version;
    auto chunk = loader.GetChunkOrFail(ChunkType::pxaGpio, SAVESTATE_VERSION, "pxa gpio", version);
    if (!chunk) return;

    LoadChunkHelper helper(*chunk);
    gpio->holdOutputs = false;
    memset(gpio->heldDirs, 0, sizeof(gpio->heldDirs));
    memset(gpio->heldLatches, 0, sizeof(gpio->heldLatches));
    gpio->DoSaveLoad(helper, version);
}

template void pxaGpioSave<Savestate<ChunkType>>(PxaGpio *gpio, Savestate<ChunkType> &savestate);
template void pxaGpioSave<SavestateProbe<ChunkType>>(PxaGpio *gpio,
                                                     SavestateProbe<ChunkType> &savestate);
template void pxaGpioLoad<SavestateLoader<ChunkType>>(PxaGpio *gpio,
                                                      SavestateLoader<ChunkType> &loader);

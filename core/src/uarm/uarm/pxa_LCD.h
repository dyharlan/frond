//(c) uARM project    https://github.com/uARM-Palm/uARM    uARM@dmitry.gr

#ifndef _PXA_LCD_H_
#define _PXA_LCD_H_

#include "CPU.h"
#include "mem.h"
#include "pxa_IC.h"

struct MemoryBuffer;
struct PxaLcd;
class SoC;

struct PxaLcd *pxaLcdInit(struct ArmMem *physMem, class SoC *soc, struct PxaIc *ic,
                          struct MemoryBuffer *buffer, uint16_t width, uint16_t height, bool pxa270, bool spitz = false);

void pxaLcdResetPaletteBuffer(struct PxaLcd *lcd);

void pxaLcdTick(struct PxaLcd *lcd);
void pxaLcdTickSpitz(PxaLcd* lcd, uint64_t now, uint32_t clockHz, uint8_t brightness, bool qvga);
bool pxaLcdSpitzHsync(const PxaLcd* lcd, uint64_t now, uint32_t clockHz);
bool pxaLcdSpitzVsync(const PxaLcd* lcd, uint64_t now, uint32_t clockHz);
// Fast VSYNC wait skip: whether the LCD is on and VSYNC reads high (or low) at now, and in *edge the ns until
// it changes.
bool pxaLcdSpitzVsyncSpan(const PxaLcd* lcd, uint64_t now, uint32_t clockHz, bool high, uint64_t* edge);

uint32_t *pxaLcdGetPendingFrame(struct PxaLcd *lcd);
void pxaLcdResetPendingFrame(struct PxaLcd *lcd);

void pxaLcdSetFramebufferDirty(struct PxaLcd *lcd);
void pxaLcdSetBrightness(PxaLcd* lcd, uint8_t brightness);

bool pxaLcdIsEnabled(struct PxaLcd *lcd);

template <typename T>
void pxaLcdSave(struct PxaLcd *lcd, T &savestate, bool pxa270 = false);

template <typename T>
void pxaLcdLoad(struct PxaLcd *lcd, T &loader);

#endif

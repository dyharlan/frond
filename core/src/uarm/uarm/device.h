//(c) uARM project    https://github.com/uARM-Palm/uARM    uARM@dmitry.gr

#ifndef _DEVICE_H_
#define _DEVICE_H_

#include <functional>
#include <string>

#include <cstdint>
#include <cstdio>

#include "BatteryPower.h"
#include "CardBacking.h"
#include "SoC.h"
#include "device_type5.h"
#include "get_emu_time.h"
#include "keys.h"
#include "mem.h"
#include "nand.h"
#include "pxa_AC97.h"
#include "pxa_GPIO.h"
#include "pxa_I2C.h"
#include "pxa_I2S.h"
#include "pxa_SSP.h"
#include "pxa_UART.h"
#include "reschedule.h"
#include "vSD.h"

#define DEVICE_PERIODIC_TIER0 0
#define DEVICE_PERIODIC_TIER1 1

struct AudioQueue;
struct MemoryStickController;
struct PxaDma;

struct SocPeriphs {
    // in to deviceSetup
    struct PxaAC97 *ac97;
    struct PxaGpio *gpio;
    struct PxaIc *ic;
    struct PxaDma *dma;
    struct PxaI2c *i2c;
    struct PxaI2s *i2s;
    struct PxaPwm *pwm0;
    struct PxaPwrClk *pwrClk;
    struct PxaSsp *ssp;
    struct PxaSsp *ssp2;  // assp for xscale
    struct PxaSsp *ssp3;  // nssp for scale
    struct ArmMem *mem;
    class SoC *soc;

    // PXA order: ffUart, hwUart, stUart, btUart
    struct PxaUart *uarts[4];

    void *adc;  // some cases need this
    void *kpc;  // some cases need this

    // out from deviceSetup
    struct NAND *nand;
    struct PxaUart *dbgUart;
    struct PxaUart *btUart;
};

enum RamTermination {  // what's after ram in phys map? (some devices probe)
    RamTerminationMirror,
    RamTerminationWriteIgnore,
    RamTerminationNone,
};

struct Device;
struct MemoryBuffer;

// simple queries
enum RamTermination deviceGetRamTerminationStyle(void);
uint_fast8_t deviceGetSocRev(void);

// device handling
// Stop execution and finish all bus dispatch before destroying a board.
void deviceDestroy(struct Device *dev);
void deviceBeginReset(struct Device *dev);
void deviceEndReset(struct Device *dev);
struct Device *deviceSetup(enum DeviceType5 type, struct SocPeriphs *sp,
                           struct Reschedule reschedule, struct GetEmuTime getEmuTime,
                           struct Keypad *kp, struct VSD *vsd, uint8_t *nandContent,
                           size_t nandSize, const struct MemoryBuffer *nandPageBuffer);
void deviceKey(struct Device *dev, uint32_t key, bool down);
bool devicePanelEnabled(Device*);
uint8_t deviceSpitzPanelBrightness(const Device*);
bool deviceSpitzPanelQvga(const Device*);
bool deviceHoldSwitchOn(Device*);
void devicePeriodic(struct Device *dev, uint32_t tier);
void deviceNetworkPeriodic(Device* dev);
struct AudioInputSource;
struct AudioInputDemand;
AudioInputDemand deviceInputDemand(Device *);
void deviceSetInputSource(Device *, const AudioInputSource *);
struct CameraSource;
// The Zire 72 camera's host picture source; other boards ignore it. Disarming or fencing the
// microphone input does the same to the camera.
void deviceSetCameraSource(Device *, const CameraSource *);
bool deviceHasCamera(Device *);
// GPIO7 is high on the charger or with the USB data cable attached.
void deviceSetZire31UsbCable(Device*, bool attached);
bool deviceZire31UsbCableAttached(const Device*);
// The PXA27x sleep reset puts the camera interface back to its cold values.
void deviceCameraSleepReset(Device *);
void deviceFenceInput(Device *, bool);
void deviceDisarmInput(Device *);
void deviceAudioSleepReset(Device *);
void deviceAudioAdvance(Device *, uint64_t ns);
void devicePcmPeriodic(struct Device *dev);
void deviceTouch(struct Device *dev, int x, int y);

bool deviceTaskRequired(struct Device *dev, uint32_t tier);

void deviceSetAudioQueue(struct Device *dev, struct AudioQueue *audioQueue);

bool deviceI2sConnected();
bool deviceTg50IrPowerEnabled(Device *);
bool deviceSpitzIrPowerEnabled(const Device*);
inline constexpr unsigned spitzUsbVbus = 35;
inline constexpr unsigned spitzUsbHostPower = 37;
inline constexpr unsigned spitzUsbDeviceRole = 41;

void deviceTg50SetUsbCable(Device *, bool connected);
void deviceTg50SetAccessoryAux(Device *, uint16_t mV);
void deviceTg50SetConnectorEmpty(Device *);
// The battery setting (a machine setting, not saved with the session). Applies now and again after every
// load and reset. False on a board with no battery input modelled yet.
bool deviceSetBattery(Device *, const BatteryPower &);
bool deviceBatterySupported(Device *);

struct SpitzPowerState;
bool deviceSetSpitzPower(Device*, const BatteryPower&, bool locked);
bool deviceSetSpitzBatteryDoorLocked(Device*, bool locked);
bool deviceGetSpitzPower(const Device*, SpitzPowerState&);
void deviceSetCodecHeadphones(Device*, bool in);
uint16_t deviceTg50AccessoryAuxCode(Device *);
bool deviceTg50UsbCableAttached(Device *);
bool deviceTg50UsbListening(Device *);
void deviceSetTransportObserver(Device *, void (*)(void *), void *);

void deviceSetSdCardInserted(struct Device *dev, bool inserted);

enum DeviceType5 deviceGetType(struct Device *dev);
bool deviceMountMicrodrive(Device* dev, const char* path, bool writable, const char* mediaId);
bool deviceFlushMicrodrive(const Device* dev);
bool deviceForEachMicrodriveChange(const Device* dev, const CardBacking::OverlayFn& fn);
bool deviceWriteMicrodriveBase(Device* dev, uint64_t offset, const void* data, size_t count);
bool deviceResetMicrodriveOverlay(Device* dev);
struct SpitzPcmcia;
SpitzPcmcia* deviceSpitzPcmcia(Device* dev);
bool deviceInsertCompactFlash(Device* dev, bool writeProtected);
void deviceEjectCompactFlash(Device* dev);
bool deviceCompactFlashInserted(const Device* dev);
void deviceSetCompactFlashWriteProtect(Device* dev, bool locked);
void deviceSetCompactFlashSwapOnLoad(Device* dev, bool allow);
bool deviceSpitzSdPowered(const Device* dev);
void deviceObserveSpitzSdPower(Device* dev, void (*callback)(void*), void* context);
void deviceSetSpitzLid(Device* dev, bool closed, bool swivelled);
bool deviceSpitzLidClosed(const Device* dev);
bool deviceSpitzSwivelled(const Device* dev);
bool deviceSpitzRemoteInserted(const Device* dev);
void deviceSetSpitzRemote(Device* dev, bool inserted);
bool deviceSetSpitzRemoteKey(Device* dev, SpitzRemoteKey key, bool down);

template <typename T>
void deviceSave(struct Device *dev, T &savestate);

template <typename T>
void deviceLoad(struct Device *dev, T &loader, bool preserveInput = false);
std::function<void()> deviceCaptureInput(struct Device *dev);

// Optional virtual H4 controller, native Unix socket. No host adapter ownership.
bool deviceSetBluetooth(Device*,const std::string& socketPath,std::string& error);
std::string deviceBluetoothState(Device*);
void deviceBeginBluetoothCheckpoint(Device*);
void deviceEndBluetoothCheckpoint(Device*,bool sleeping=false);
void deviceBluetoothStateReplaced(Device*);
void deviceSuspendBluetooth(Device*);
void deviceServiceBluetoothReset(Device*);
void deviceBluetoothPinsChanged(Device*);
void deviceStopBluetooth(Device*);


MemoryStickController* deviceMemoryStick(Device*);
#endif

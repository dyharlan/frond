#ifndef _DEVICE_TYPE5_H_
#define _DEVICE_TYPE5_H_

enum DeviceType5 {
    deviceTypeE2 = 0,
    deviceTypeFrankenE2 = 1,
    deviceTypePV = 2,
    deviceTypeTX = 3,
    deviceTypeZire72 = 4,
    deviceTypeTG50 = 5,
    deviceTypeIIIx = 6,
    deviceTypeDana = 7,
    deviceTypeDanaWireless = 8,
    deviceTypeZodiac2 = 9,
    deviceTypeIIIe = 10,
    deviceTypeIIIxe = 11,
    deviceTypeV = 12,
    deviceTypeVx = 13,
    deviceTypeM100 = 14,
    deviceTypeM105 = 15,
    deviceTypeM125 = 16,
    deviceTypeM500 = 17,
    deviceTypeC500 = 18,
    deviceTypeIIIc = 19,
    deviceTypeM505 = 20,
    deviceTypeM515 = 21,
    deviceTypeM130 = 22,
    deviceTypeM520 = 23,
    deviceTypeT415 = 24,
    deviceTypeRx1950 = 25,
    deviceTypeZodiac1 = 26,
    deviceTypePalmIII = 27,
    deviceTypeSpitz = 28,
    deviceTypePsionRevo = 29,
    deviceTypePsionRevoPlus = 30,
    deviceTypePsionRevo618c = 31,
    deviceTypePilotProfessional = 32,
    deviceTypePilotPersonal = 33,
    deviceTypePilot1000 = 34,
    deviceTypePilot5000 = 35,
    deviceTypePilot2MbUpgrade = 36,
    deviceTypePilotOriginal2MbUpgrade = 37,
    deviceTypeZire31 = 38,
    deviceTypePalmZ22 = 39,
    deviceTypeAkita = 40,
    deviceTypeBorzoi = 41,
    deviceTypeTerrier = 42,
    deviceTypeInvalid = -1
};

inline constexpr bool deviceTypeIsZaurus5(int deviceType) {
    return deviceType == deviceTypeSpitz || deviceType == deviceTypeAkita ||
           deviceType == deviceTypeBorzoi || deviceType == deviceTypeTerrier;
}

inline constexpr bool deviceTypeHasZaurusMicrodrive5(int deviceType) {
    return deviceTypeIsZaurus5(deviceType) && deviceType != deviceTypeAkita;
}

#endif  // _DEVICE_TYPE5_H_

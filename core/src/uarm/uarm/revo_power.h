#ifndef FROND_REVO_POWER_H
#define FROND_REVO_POWER_H

// The Revo's battery and mains inputs from the machine's battery setting (BatteryPower.h). SocRevo applies them
// from SetBattery and again after a reset or a state load (WindermereMachine::setPower).
//
// What EKern reads (1.06(390)):
// - ADC channel 2 (battery) and 6 (a reference), each as n * 3600 / 4096 mV; the battery is
//   channel 2 * 1300 / channel 6 mV (0x50004130, 0x50004224).
// - PWRSR bit 7: mains in (the dock or the mains adapter). PB7 with mains in: the charger is running, which
//   picks EKern's charging voltage table (0x50004860).
// - The charge from the voltage (0x50004820): a percentage from one of two tables in 50 mV steps from
//   2050 mV (0x50028608), straight in between, times the capacity (620 mAh) over 100, rounded down. The
//   level shown is (charge - 186) * 100 / 434 (0 at 30 % of the capacity, 100 at all of it, 0x50004e18);
//   at 0 with no mains EKern shows Recharge! and switches off.
// - The BQ2018 gauge (revo_gauge.h): after the first reading EKern sets the gauge up with that charge and
//   follows the counts, at 16 counts a mAh, charge counts at 78 % (EEPROM word 8, EKern's defaults).
// - Battery low: an FIQ EKern enables and acknowledges with BLEOI (0x500085cc).
// ASSUMPTION "Revo battery inputs": channel 6 reads 1300 mV (1479), PB7 high only while charging, and the
// battery low line asserts on battery at level 0 (a press of On then sees EKern's Recharge! and power off).
// ASSUMPTION "Revo charge light": the dock's red light is on while charging (BatteryPower::ChargeInProgress).

#include <cstdint>
#include <cstdlib>

#include "BatteryPower.h"

namespace revoPower {
// EKern's defaults (revo_eeprom.h keeps them): capacity, empty level, counts a mAh, charge efficiency.
constexpr int capacityMah = 620, emptyMah = 186, countsPerMah = 16;
constexpr unsigned chargeEfficiency = 78;
constexpr uint16_t referenceCount = 1479;
constexpr unsigned referenceChannel = 6, batteryChannel = 2;

// Percent of capacity at 2050 + 50 i mV, on battery and while charging (0x50028608).
constexpr double onBattery[26] = {0.0,   0.15,  0.76,  1.68,  2.91,  4.59,  7.03,  10.86, 17.43,
                                  28.59, 45.26, 81.35, 88.07, 92.51, 95.72, 98.17, 99.69, 100.0,
                                  100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0, 100.0};
constexpr double charging[26] = {0.0,  0.0,  0.0,  0.0,  0.0,   0.65,  0.7,   0.74,  0.76,
                                 0.9,  1.07, 1.21, 1.52, 2.44,  4.57,  8.58,  19.63, 48.12,
                                 69.58, 78.78, 86.0, 92.0, 95.0, 98.0, 99.0, 100.0};

// EKern's charge in mAh for a battery voltage (0x50004820).
inline int chargeMah(int mv, bool charger) {
    if (mv <= 2050) return 0;
    if (mv > 3299) return capacityMah;
    const double* t = charger ? charging : onBattery;
    double percent = 0;
    for (int i = 0; i <= 24; ++i) {
        const int start = 2050 + 50 * i;
        if (mv >= start && mv < start + 50) percent = t[i] + (t[i + 1] - t[i]) * (mv - start) / 50.0;
    }
    return int(percent * capacityMah / 100.0);
}

// The level EKern shows for a charge (0x50004e18).
inline unsigned levelFor(int mah) {
    const int p = (mah - emptyMah) * 100 / (capacityMah - emptyMah);
    return p > 99 ? 100 : p < 0 ? 0 : unsigned(p);
}

// The battery's mV as EKern works it out from the two channels.
inline int batteryMv(uint16_t battery, uint16_t reference) {
    const int b = int(battery) * 3600 / 4096, r = int(reference) * 3600 / 4096;
    return r ? b * 1300 / r : 0;
}

// The charge in the middle of percent's band, in mAh times 100 (so the middle stays whole).
constexpr int middleCentiMah(unsigned percent) {
    return percent >= 100 ? capacityMah * 100 : emptyMah * 100 + int(percent) * (capacityMah - emptyMah) + (capacityMah - emptyMah) / 2;
}

// Channel 2 for a level: of the counts EKern reads as that level, the one whose charge is nearest the middle of
// its band; the nearest level's where none reads it (31, 33, 63, 65, 68 and 72 on battery, where a count
// moves the charge more than a level).
inline uint16_t batteryCount(unsigned percent, bool charger) {
    if (percent > 100) percent = 100;
    const int want = middleCentiMah(percent);
    uint16_t best = 0;
    int bestLevelGap = 1000, bestGap = 1 << 30;
    for (int n = 0; n < 4096; ++n) {
        const int mah = chargeMah(batteryMv(uint16_t(n), referenceCount), charger);
        const int levelGap = std::abs(int(levelFor(mah)) - int(percent));
        const int gap = std::abs(mah * 100 - want);
        if (levelGap < bestLevelGap || (levelGap == bestLevelGap && gap < bestGap)) {
            best = uint16_t(n);
            bestLevelGap = levelGap;
            bestGap = gap;
        }
    }
    return best;
}

struct Inputs {
    uint16_t battery = 0, reference = referenceCount;
    bool mains = false, charger = false, batteryLow = false, chargeLight = false;
    // The gauge's charge in counts.
    int64_t gaugeCounts = 0;
};

inline Inputs inputs(const BatteryPower& b) {
    Inputs in;
    in.mains = b.ExternalPower();
    in.charger = b.ChargeInProgress();
    in.chargeLight = in.charger;
    in.battery = batteryCount(b.Percent(), in.charger);
    in.batteryLow = !in.mains && b.Percent() == 0;
    in.gaugeCounts = int64_t(middleCentiMah(b.Percent())) * countsPerMah / 100;
    return in;
}
}

#endif

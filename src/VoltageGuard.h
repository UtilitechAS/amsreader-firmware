/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 *
 */

#ifndef _VOLTAGEGUARD_H
#define _VOLTAGEGUARD_H

// Below this the ESP would not run, so the reading is wrong (same limit as the status page)
#define VCC_MIN_READING 2.0f
// Lower end of the operating range
#define VCC_MIN_OPERATING 2.8f
// Above this the reading is wrong or the divider is not calibrated
#define VCC_MAX_READING 3.4f
// A drop is never measured from a higher level than this
#define VCC_MAX_BASELINE 3.3f

// Decides if the supply of a bus powered device has dropped, compared to the highest level seen.
// A single low reading must never disable the check: that is when it is needed the most.
class VoltageGuard {
public:
    // True if vcc is less than `range` below the baseline, or if the reading can not be trusted
    bool isOptimal(float vcc, float range) {
        // Written so that NaN is not trusted either. The baseline is left alone, so the
        // check works again on the next good reading
        if(!(vcc >= VCC_MIN_READING && vcc <= VCC_MAX_READING)) return true;

        // Already low on the very first reading: either the capacitor is still charging or the
        // divider reads low. Start from this level, so the device is not held back waiting for a
        // voltage it may never reach. The baseline follows when the voltage rises
        if(!started && vcc < VCC_MIN_OPERATING) baseline = vcc;
        started = true;

        if(vcc > baseline) baseline = cap(vcc);
        return baseline - vcc < range;
    }

    // Accept this level as the highest we will get
    void setBaseline(float vcc) {
        if(!(vcc >= VCC_MIN_READING)) return;
        baseline = cap(vcc);
        started = true;
    }

    float getBaseline() const { return baseline; }

private:
    // Close to max as a start: a Pow-U that reboots with a low voltage must not take that as max
    float baseline = 3.28f;
    bool started = false;

    static float cap(float vcc) { return vcc > VCC_MAX_BASELINE ? VCC_MAX_BASELINE : vcc; }
};

#endif

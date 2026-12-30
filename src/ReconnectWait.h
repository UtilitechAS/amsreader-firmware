/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 *
 */

#ifndef _RECONNECTWAIT_H
#define _RECONNECTWAIT_H

#include <stdint.h>

// How long a bus powered device waits for optimal voltage before it settles for less
#define RECONNECT_VOLTAGE_WAIT 60000

// Decides if a device without network may try to connect, given the supply voltage.
// Connecting draws a lot of current, so it is worth waiting for the capacitor to charge, but
// the voltage may have settled at a lower level and then waiting longer does not help.
class ReconnectWait {
public:
    // optimal:    connect right away
    // sufficient: high enough to stay connected, accepted when the wait is over
    bool mayConnect(uint32_t now, bool optimal, bool sufficient) {
        if(!optimal) {
            if(!waiting) {
                waiting = true;
                waitStart = now;
            }
            if(now - waitStart < RECONNECT_VOLTAGE_WAIT || !sufficient) return false;
        }
        // If this attempt fails with low voltage, the next one waits again
        waiting = false;
        return true;
    }

    // Call when connected, so that the next outage gets a full wait
    void reset() { waiting = false; }

private:
    bool waiting = false;
    uint32_t waitStart = 0;
};

#endif

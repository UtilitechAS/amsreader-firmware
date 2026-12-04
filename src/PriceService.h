/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */

#ifndef _PRICESERVICE_H
#define _PRICESERVICE_H

#include <vector>

#include "TimeLib.h"
#include "Timezone.h"
#if defined(AMS_REMOTE_DEBUG)
#include "RemoteDebug.h"
#endif
#include "AmsConfiguration.h"
#include "EntsoeA44Parser.h"

#if defined(ESP8266)
	#include <ESP8266HTTPClient.h>
#elif defined(ESP32) // ARDUINO_ARCH_ESP32
	#include <HTTPClient.h>
#else
	#warning "Unsupported board type"
#endif

#define SSL_BUF_SIZE 512

#define PRICE_DAY_MO 0x01
#define PRICE_DAY_TU 0x02
#define PRICE_DAY_WE 0x04
#define PRICE_DAY_TH 0x08
#define PRICE_DAY_FR 0x10
#define PRICE_DAY_SA 0x12
#define PRICE_DAY_SU 0x14

#define PRICE_TYPE_FIXED 0x00
#define PRICE_TYPE_ADD 0x01
#define PRICE_TYPE_PCT 0x02
#define PRICE_TYPE_SUBTRACT 0x03

// Maximum number of price modifiers. At the largest possible entry (about 210 bytes) the cloud
// connector's price message for 16 modifiers is about 3.5 KB, inside its 4 KB buffer
#define PRICE_CONFIG_MAX 16

struct PriceConfig {
    char name[32];
    uint8_t direction;
    uint8_t days;
    uint32_t hours;
    uint8_t type;
    uint32_t value;
    uint8_t start_month;
    uint8_t start_dayofmonth;
    uint8_t end_month;
    uint8_t end_dayofmonth;
};

struct AmsPriceV2Header {
    char currency[4];
    char measurementUnit[4];
    char source[4];
    uint8_t resolutionInMinutes;
    bool differentExportPrices;
    uint8_t numberOfPoints;
};

class PriceService {
public:
    #if defined(AMS_REMOTE_DEBUG)
    PriceService(RemoteDebug*);
    #else
    PriceService(Stream*);
    #endif
    void setup(PriceServiceConfig&);
    void setTimezone(Timezone* tz);
    bool loop();

    char* getToken();
    char* getCurrency();
    char* getArea();
    char* getSource();

    uint8_t getResolutionInMinutes();
    uint8_t getNumberOfPointsAvailable();
    uint8_t getCurrentPricePointIndex();

    bool isExportPricesDifferentFromImport();

    bool hasPrice() { return hasPrice(PRICE_DIRECTION_IMPORT); }
    bool hasPrice(uint8_t direction) { return getCurrentPrice(direction) != PRICE_NO_VALUE; }
    bool hasPricePoint(uint8_t direction, int8_t point) { return getPricePoint(direction, point) != PRICE_NO_VALUE; }
    bool hasAnyPrice() { return getLastKnownPricePoint(PRICE_DIRECTION_IMPORT) > -1 || getLastKnownPricePoint(PRICE_DIRECTION_EXPORT) > -1; }
    bool hasFixedPrice();
    bool isDynamicPriceNeeded(); // False when a fixed price covers the whole horizon, making the dynamic price irrelevant
    int16_t getLastKnownPricePoint(uint8_t direction); // Last point from the current one onwards that we know a price for, -1 if none
    
    float getCurrentPrice(uint8_t direction);
    float getPricePoint(uint8_t direction, uint8_t point);
    float getPriceForRelativeHour(uint8_t direction, int8_t hour); // If not 60min interval, average

    std::vector<PriceConfig>& getPriceConfig();
    void setPriceConfig(uint8_t index, PriceConfig &priceConfig);
    void cropPriceConfig(uint8_t size);

    int16_t getLastError();

    bool load();
    bool save();

private:
    #if defined(AMS_REMOTE_DEBUG)
    RemoteDebug* debugger;
    #else
    Stream* debugger;
    #endif
    PriceServiceConfig* config = NULL;
    HTTPClient* http = NULL;

    uint8_t currentDay = 0, currentPricePoint = 0;
    uint8_t tomorrowFetchMinute = 15; // How many minutes over 13:00 should it fetch prices
    uint8_t nextFetchDelayMinutes = 15;
    uint64_t lastTodayFetch = 0;
    uint64_t lastTomorrowFetch = 0;
    uint64_t lastCurrencyFetch = 0;
    PricesContainer* today = NULL;
    PricesContainer* tomorrow = NULL;

    std::vector<PriceConfig> priceConfig;

    Timezone* tz = NULL;
    Timezone* entsoeTz = NULL;

    bool hub = false;
    uint8_t* key = NULL;
    uint8_t* auth = NULL;

    float currencyMultiplier = 0;

    int16_t lastError = 0;

    bool dynamicPriceNeeded = true;
    bool dynamicPriceNeedKnown = false;
    bool calculateDynamicPriceNeed();

    PricesContainer* fetchPrices(time_t);
    bool retrieve(const char* url, Stream* doc);
    float getCurrencyMultiplier(const char* from, const char* to, time_t t);
    bool timeIsInPeriod(tmElements_t tm, PriceConfig pc);
    float getFixedPrice(uint8_t direction, uint8_t point);
    float getEnergyPricePoint(uint8_t direction, uint8_t point);
};
#endif

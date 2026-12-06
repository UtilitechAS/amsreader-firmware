/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */

#include "PriceService.h"
#include <EEPROM.h>
#include "Uptime.h"
#include "TimeLib.h"
#include "DnbCurrParser.h"
#include "FirmwareVersion.h"
#include <LittleFS.h>
#include "AmsStorage.h"
#include "hexutils.h"
#include "LocalDay.h"

#include "GcmParser.h"

#if defined(ESP32)
#include <esp_task_wdt.h>
#endif

#if defined(AMS_REMOTE_DEBUG)
PriceService::PriceService(RemoteDebug* Debug) : priceConfig(std::vector<PriceConfig>()) {
#else
PriceService::PriceService(Stream* Debug) : priceConfig(std::vector<PriceConfig>()) {
#endif
    debugger = Debug;

    // Entso-E uses CET/CEST
    TimeChangeRule CEST = {"CEST", Last, Sun, Mar, 2, 120};
	TimeChangeRule CET = {"CET ", Last, Sun, Oct, 3, 60};
	entsoeTz = new Timezone(CEST, CET);
    tz = entsoeTz;

    tomorrowFetchMinute = 15 + random(45); // Random between 13:15 and 14:00
}

void PriceService::setup(PriceServiceConfig& config) {
    if(this->config == NULL) {
        this->config = new PriceServiceConfig();
    }
    memcpy(this->config, &config, sizeof(config));
    if(this->config->resolutionInMinutes != 15 && this->config->resolutionInMinutes != 60) {
        this->config->resolutionInMinutes = 60;
    }

    lastTodayFetch = lastTomorrowFetch = lastCurrencyFetch = 0;
    if(today != NULL) delete today;
    if(tomorrow != NULL) delete tomorrow;
    today = tomorrow = NULL;

    if(http != NULL) {
        delete http;
    }
    http = new HTTPClient();
    http->setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http->setReuse(false);
    http->setTimeout(60000);
    http->setUserAgent("ams2mqtt/" + String(FirmwareVersion::VersionString));

    #if defined(AMS2MQTT_PRICE_KEY)
        key = new uint8_t[16] AMS2MQTT_PRICE_KEY;
        hub = true;
    #else
        hub = false;
    #endif
    #if defined(AMS2MQTT_PRICE_AUTHENTICATION)
        auth = new uint8_t[16] AMS2MQTT_PRICE_AUTHENTICATION;
        hub = hub && true;
    #else
        hub = false;
    #endif

    load();
    dynamicPriceNeedKnown = false;
}

void PriceService::setTimezone(Timezone* tz) {
    this->tz = tz;
}

char* PriceService::getToken() {
    return ""; // Currently the implementation is not working, so lets disable it for al. Old code: this->config->entsoeToken;
}

char* PriceService::getCurrency() {
    return this->config->currency;
}

char* PriceService::getArea() {
    return this->config->area;
}

char* PriceService::getSource() {
    if(this->today != NULL && this->tomorrow != NULL) {
        if(strcmp(this->today->getSource(), this->tomorrow->getSource()) == 0) {
            return this->today->getSource();
        } else {
            return "MIX";
        }
    } else if(today != NULL) {
        return this->today->getSource();
    } else if(tomorrow != NULL) {
        return this->tomorrow->getSource();
    } else if(hasFixedPrice()) {
        return "FIX"; // Fixed price
    }
    return "";
}

uint8_t PriceService::getResolutionInMinutes() {
    return today != NULL ? today->getResolutionInMinutes() : 60;
}

uint8_t PriceService::getNumberOfPointsAvailable() {
    if(today == NULL) return getResolutionInMinutes() == 15 ? 192 : 48;
    if(tomorrow != NULL) return today->getNumberOfPoints() + tomorrow->getNumberOfPoints();
    return today->getNumberOfPoints();
}

bool PriceService::hasFixedPrice() {
    for (uint8_t i = 0; i < priceConfig.size(); i++) {
        if(priceConfig.at(i).type == PRICE_TYPE_FIXED) {
            return true;
        }
    }
    return false;
}

bool PriceService::isDynamicPriceNeeded() {
    if(!dynamicPriceNeedKnown) {
        dynamicPriceNeeded = calculateDynamicPriceNeed();
        dynamicPriceNeedKnown = true;
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("(PriceService) Dynamic price is %sneeded\n"), dynamicPriceNeeded ? "" : "not ");
    }
    return dynamicPriceNeeded;
}

bool PriceService::calculateDynamicPriceNeed() {
    if(!hasFixedPrice()) return true;

    time_t ts = time(nullptr);
    tmElements_t tm;
    breakTime(entsoeTz->toLocal(ts), tm);
    tm.Hour = tm.Minute = tm.Second = 0;
    time_t startOfDay = entsoeTz->toUTC(makeTime(tm));

    // Fixed price periods have hour granularity, and we can be asked for any hour of
    // today and tomorrow, so those 48 hours are the whole horizon. Anchored at the start
    // of today rather than at the current point, as the day cost is calculated backwards
    // from midnight.
    for(uint8_t hour = 0; hour < 48; hour++) {
        breakTime(tz->toLocal(startOfDay + (hour * SECS_PER_HOUR)), tm);
        tm.Minute = tm.Second = 0;

        uint8_t covered = 0;
        for(uint8_t i = 0; i < priceConfig.size(); i++) {
            PriceConfig pc = priceConfig.at(i);
            if(pc.type != PRICE_TYPE_FIXED) continue;
            if(!timeIsInPeriod(tm, pc)) continue;
            covered |= pc.direction;
        }
        if((covered & PRICE_DIRECTION_BOTH) != PRICE_DIRECTION_BOTH) return true;
    }
    return false;
}

int16_t PriceService::getLastKnownPricePoint(uint8_t direction) {
    // Searching backwards, as the common case is that we know the price all the way
    // to the end of the horizon and can return on the first probe.
    uint8_t currentPricePointIndex = getCurrentPricePointIndex();
    for(int16_t point = getNumberOfPointsAvailable() - 1; point >= currentPricePointIndex; point--) {
        if(getPricePoint(direction, point) != PRICE_NO_VALUE) {
            return point;
        }
    }
    return -1;
}

bool PriceService::isExportPricesDifferentFromImport() {
    for (uint8_t i = 0; i < priceConfig.size(); i++) {
        PriceConfig pc = priceConfig.at(i);
        if(pc.direction != PRICE_DIRECTION_BOTH) {
            return true;
        }
    }
    return today != NULL && today->isExportPricesDifferentFromImport();
}

float PriceService::getPricePoint(uint8_t direction, uint8_t point) {
    float value = getFixedPrice(direction, point);
    if(value == PRICE_NO_VALUE) value = getEnergyPricePoint(direction, point);
    if(value == PRICE_NO_VALUE) return PRICE_NO_VALUE;

    tmElements_t tm;
    time_t ts = time(nullptr);
    breakTime(entsoeTz->toLocal(ts), tm);
    tm.Hour = tm.Minute = tm.Second = 0;
    ts = entsoeTz->toUTC(makeTime(tm)) + (point * SECS_PER_MIN * getResolutionInMinutes());
    breakTime(tz->toLocal(ts), tm);

    for (uint8_t i = 0; i < priceConfig.size(); i++) {
        PriceConfig pc = priceConfig.at(i);
        if(pc.type == PRICE_TYPE_FIXED) continue;
        if((pc.direction & direction) != direction) continue;
        if(!timeIsInPeriod(tm, pc)) continue;
        float pcVal = pc.value / 10000.0;

        switch(pc.type) {
            case PRICE_TYPE_ADD:
                value += pcVal;
                break;
            case PRICE_TYPE_SUBTRACT:
                value -= pcVal;
                break;
            case PRICE_TYPE_PCT:
                value += (pcVal * value) / 100.0;
                break;
        }
    }

    return value;
}

float PriceService::getCurrentPrice(uint8_t direction) {
    time_t ts = time(nullptr);
    uint8_t pos = getCurrentPricePointIndex();

    return getPricePoint(direction, pos);
}

float PriceService::getEnergyPricePoint(uint8_t direction, uint8_t point) {
    uint8_t pos = point;
    
    float multiplier = 1.0;
    uint8_t numberOfPointsToday = 24;
    if(today != NULL) {
        numberOfPointsToday = today->getNumberOfPoints();
    }

    float value = PRICE_NO_VALUE;
    if(pos >= numberOfPointsToday) {
        pos = pos - numberOfPointsToday;
        if(tomorrow == NULL)
            return PRICE_NO_VALUE;
        if(pos >= tomorrow->getNumberOfPoints()) return PRICE_NO_VALUE;
        if(!tomorrow->hasPrice(pos, direction))
            return PRICE_NO_VALUE;
        value = tomorrow->getPrice(pos, direction);
        float mult = getCurrencyMultiplier(tomorrow->getCurrency(), config->currency, time(nullptr));
        if(mult == 0) return PRICE_NO_VALUE;
        multiplier *= mult;
    } else if(pos >= 0) {
        if(today == NULL)
            return PRICE_NO_VALUE;
        if(!today->hasPrice(pos, direction))
            return PRICE_NO_VALUE;
        value = today->getPrice(pos, direction);
        float mult = getCurrencyMultiplier(today->getCurrency(), config->currency, time(nullptr));
        if(mult == 0) return PRICE_NO_VALUE;
        multiplier *= mult;
    }
    return value == PRICE_NO_VALUE ? PRICE_NO_VALUE : value * multiplier;
}

float PriceService::getPriceForRelativeHour(uint8_t direction, int8_t hour) {
    time_t ts = time(nullptr);

    time_t startOfDay = localMidnightUtc(entsoeTz, ts);
    uint8_t targetHour = hoursSinceLocalMidnight(entsoeTz, ts) + hour;

    if((ts + (hour * SECS_PER_HOUR)) < startOfDay) {
        return PRICE_NO_VALUE;
    }

    if(getResolutionInMinutes() == 60) {
        return getPricePoint(direction, targetHour);
    }

    float valueSum = 0.0f;
    uint8_t valueCount = 0;
    float indexIncrements = 60.0 / today->getResolutionInMinutes();
    uint8_t priceMapIndexStart = (uint8_t) floor(indexIncrements * targetHour);
    uint8_t priceMapIndexEnd = (uint8_t) ceil(indexIncrements * (targetHour+1));

    for(uint8_t mi = priceMapIndexStart; mi < priceMapIndexEnd; mi++) {
        float val = getPricePoint(direction, mi);
        if(val == PRICE_NO_VALUE) continue;
        valueSum += val;
        valueCount++;
    }
    if(valueCount == 0) return PRICE_NO_VALUE;
    return valueSum / valueCount;
}

float PriceService::getFixedPrice(uint8_t direction, uint8_t point) {
    time_t ts = time(nullptr);

    tmElements_t tm;
    breakTime(entsoeTz->toLocal(ts), tm);
    tm.Hour = tm.Minute = tm.Second = 0;
    ts = entsoeTz->toUTC(makeTime(tm)) + (point * SECS_PER_MIN * getResolutionInMinutes());
    breakTime(tz->toLocal(ts), tm);
    tm.Minute = tm.Second = 0;

    float value = PRICE_NO_VALUE;
    for (uint8_t i = 0; i < priceConfig.size(); i++) {
        PriceConfig pc = priceConfig.at(i);
        if(pc.type != PRICE_TYPE_FIXED) continue;
        if((pc.direction & direction) != direction) continue;
        if(!timeIsInPeriod(tm, pc)) continue;

        if(value == PRICE_NO_VALUE) {
            value = pc.value / 10000.0;
        } else {
            value += pc.value / 10000.0;
        }
    }
    return value;
}

bool PriceService::loop() {
    uint64_t now = millis64();
    if(now < 10000) return false; // Grace period

    time_t t = time(nullptr);
    if(t < FirmwareVersion::BuildEpoch) {
        return false;
    }

    tmElements_t tm;
    breakTime(entsoeTz->toLocal(t), tm);

    if(currentDay == 0) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("(PriceService) Day init\n"));
        currentDay = tm.Day;
        dynamicPriceNeedKnown = false;
        currentPricePoint = getCurrentPricePointIndex();
        return hasFixedPrice(); // Publish a fixed price right away, we have nothing to wait for
    }
    
    if(currentDay != tm.Day) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("(PriceService) Day reset\n"));
        if(today != NULL) delete today;
        if(tomorrow != NULL) {
            today = tomorrow;
            tomorrow = NULL;
        }
        currentDay = tm.Day;
        dynamicPriceNeedKnown = false;
        currentPricePoint = getCurrentPricePointIndex();
        return today != NULL || hasFixedPrice(); // Only trigger MQTT publish if we have todays prices, or a fixed price to fall back on.
    } else if(currentPricePoint != getCurrentPricePointIndex()) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("(PriceService) Price point reset\n"));
        currentPricePoint = getCurrentPricePointIndex();
        return today != NULL || hasFixedPrice(); // Only trigger MQTT publish if we have todays prices, or a fixed price to fall back on.
    }

    if(!config->enabled)
        return false;

    // A fixed price covering every hour in both directions makes the dynamic price
    // irrelevant, so do not spend requests on fetching it
    if(!isDynamicPriceNeeded()) {
        if(today != NULL || tomorrow != NULL) {
            if(today != NULL) delete today;
            if(tomorrow != NULL) delete tomorrow;
            today = tomorrow = NULL;
            lastTodayFetch = lastTomorrowFetch = 0;
        }
        lastError = 0;
        return false;
    }

    #ifndef AMS2MQTT_PRICE_KEY
    if(strlen(getToken()) == 0) {
        return false;
    }
    #endif
    if(strlen(config->area) == 0){
        return false;
    }
    if(strlen(config->currency) == 0) {
        return false;
    }

    bool readyToFetchForTomorrow = tomorrow == NULL && (tm.Hour > 13 || (tm.Hour == 13 && tm.Minute >= tomorrowFetchMinute)) && (lastTomorrowFetch == 0 || now - lastTomorrowFetch > (nextFetchDelayMinutes*60000));

    if(today == NULL && (lastTodayFetch == 0 || now - lastTodayFetch > (nextFetchDelayMinutes*60000))) {
        try {
            lastTodayFetch = now;
            today = fetchPrices(t);
        } catch(const std::exception& e) {
            if(lastError == 0) {
                lastError = 900;
                nextFetchDelayMinutes = 60;
            }
            today = NULL;
        }
        currentPricePoint = getCurrentPricePointIndex();
        return today != NULL; // Publish as soon as we have todays prices. Tomorrows fetch publishes again if it succeeds.
    }

    // Prices for next day are published at 13:00 CE(S)T, but to avoid heavy server traffic at that time, we will 
    // fetch with one hour (with some random delay) and retry every 15 minutes
    if(readyToFetchForTomorrow) {
        try {
            lastTomorrowFetch = now;
            tomorrow = fetchPrices(t+SECS_PER_DAY);
        } catch(const std::exception& e) {
            if(lastError == 0) {
                lastError = 900;
                nextFetchDelayMinutes = 60;
            }
            tomorrow = NULL;
        }
        // Next-day prices can reach the price source some minutes after 13:00 CE(S)T. Until 15:00 a
        // "not found" for tomorrow means they are late, not that the service has failed (#1345)
        if(tomorrow == NULL && lastError == 404 && tm.Hour < 15) {
            lastError = 0;
        }
        currentPricePoint = getCurrentPricePointIndex();
        return tomorrow != NULL;
    }

    return false;
}

bool PriceService::retrieve(const char* url, Stream* doc) {
    #if defined(ESP32)
        if(http->begin(url)) {
            #if defined(ESP32)
                esp_task_wdt_reset();
            #elif defined(ESP8266)
                ESP.wdtFeed();
            #endif

            int status = http->GET();

            #if defined(ESP32)
                esp_task_wdt_reset();
            #elif defined(ESP8266)
                ESP.wdtFeed();
            #endif

            if(status == HTTP_CODE_OK) {
                http->writeToStream(doc);
                http->end();
                lastError = 0;
                nextFetchDelayMinutes = 1;
                return true;
            } else {
                lastError = status;
                if(status == 429) {
                    nextFetchDelayMinutes = 15;
                } else if(status == 404) {
                    nextFetchDelayMinutes = 10;
                } else {
                    nextFetchDelayMinutes = 2;
                }
                #if defined(AMS_REMOTE_DEBUG)
                if (debugger->isActive(RemoteDebug::ERROR))
                #endif
                debugger->printf_P(PSTR("(PriceService) Communication error, returned status: %d\n"), status);
                #if defined(AMS_REMOTE_DEBUG)
                if (debugger->isActive(RemoteDebug::ERROR))
                #endif
                debugger->printf("%s", http->errorToString(status).c_str());
                #if defined(AMS_REMOTE_DEBUG)
                if (debugger->isActive(RemoteDebug::DEBUG))
                #endif
                debugger->printf("%s", http->getString().c_str());

                http->end();
                return false;
            }
        } else {
            return false;
        }
    #endif
    return false;
}

float PriceService::getCurrencyMultiplier(const char* from, const char* to, time_t t) {
    if(strcmp(from, to) == 0)
        return 1.00;

    uint64_t now = millis64();
    if(now > lastCurrencyFetch && (lastCurrencyFetch == 0 || (now - lastCurrencyFetch) > 60000)) {
        lastCurrencyFetch = now;
        
        DnbCurrParser p;

        #if defined(ESP32)
            esp_task_wdt_reset();
        #elif defined(ESP8266)
            ESP.wdtFeed();
        #endif

        float currencyMultiplier = 0;
        char buf[80];
        snprintf_P(buf, 80, PSTR("https://data.norges-bank.no/api/data/EXR/B.%s.NOK.SP?lastNObservations=1"), from);
        if(retrieve(buf, &p)) {
            currencyMultiplier = p.getValue();
            if(strncmp(to, "NOK", 3) != 0) {
                snprintf_P(buf, 80, PSTR("https://data.norges-bank.no/api/data/EXR/B.%s.NOK.SP?lastNObservations=1"), to);
                if(retrieve(buf, &p)) {
                    if(p.getValue() > 0.0) {
                        currencyMultiplier /= p.getValue();
                    } else {
                        currencyMultiplier = 0;
                    }
                } else {
                    currencyMultiplier = 0;
                }
            }
        }
        if(currencyMultiplier != 0) {
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::DEBUG))
            #endif
            debugger->printf_P(PSTR("(PriceService) Resulting currency multiplier: %.4f\n"), currencyMultiplier);
            tmElements_t tm;
            breakTime(t, tm);
            lastCurrencyFetch = now + (SECS_PER_DAY * 1000) - (((((tm.Hour * 60) + tm.Minute) * 60) + tm.Second) * 1000) + (3600000 * 6) + (tomorrowFetchMinute * 60);
            this->currencyMultiplier = currencyMultiplier;
        } else {
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::WARNING))
            #endif
            debugger->printf_P(PSTR("(PriceService) Multiplier ended in success, but without value\n"));
            lastCurrencyFetch = now + (SECS_PER_HOUR * 1000);
            if(this->currencyMultiplier == 1) return 0;
        }
    }
    return currencyMultiplier;
}

PricesContainer* PriceService::fetchPrices(time_t t) {
    if(strlen(getToken()) > 0) {
        tmElements_t tm;
        breakTime(entsoeTz->toLocal(t), tm);
        time_t e1 = localMidnightUtc(entsoeTz, t);
        time_t e2 = nextLocalMidnightUtc(entsoeTz, t);
        tmElements_t d1, d2;
        breakTime(e1, d1);
        breakTime(e2, d2);

        char buf[256];
        snprintf_P(buf, 256, PSTR("https://web-api.tp.entsoe.eu/api?securityToken=%s&documentType=A44&periodStart=%04d%02d%02d%02d%02d&periodEnd=%04d%02d%02d%02d%02d&in_Domain=%s&out_Domain=%s"), 
        getToken(), 
        d1.Year+1970, d1.Month, d1.Day, d1.Hour, 00,
        d2.Year+1970, d2.Month, d2.Day, d2.Hour, 00,
        config->area, config->area);

        #if defined(ESP32)
            esp_task_wdt_reset();
        #elif defined(ESP8266)
            ESP.wdtFeed();
        #endif

        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("(PriceService) Fetching prices for %02d.%02d.%04d\n"), tm.Day, tm.Month, tm.Year+1970);
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::DEBUG))
        #endif
        debugger->printf_P(PSTR("(PriceService)  url: %s\n"), buf);
        PricesContainer* ret = new PricesContainer("EOE");
        EntsoeA44Parser a44(ret);
        if(retrieve(buf, &a44) && ret->hasPrice(0, PRICE_DIRECTION_IMPORT)) {
            return ret;
        } else {
            delete ret;
            return NULL;
        }
    } else if(hub) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::DEBUG))
        #endif
        debugger->printf_P(PSTR("(PriceService) Going to fetch prices from hub\n"));

        tmElements_t tm;
        breakTime(entsoeTz->toLocal(t), tm);

        char buf[128];
        snprintf_P(buf, 128, PSTR("http://hub.amsleser.no/hub/price/%s/%d/%d/%d/pt%dm?currency=%s"),
            config->area,
            tm.Year+1970,
            tm.Month,
            tm.Day,
            config->resolutionInMinutes,
            config->currency
        );
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("(PriceService) Fetching prices for %02d.%02d.%04d\n"), tm.Day, tm.Month, tm.Year+1970);
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::DEBUG))
        #endif
        debugger->printf_P(PSTR("(PriceService)  url: %s\n"), buf);
        #if defined(ESP8266)
        WiFiClient client;
        client.setTimeout(5000);
        if(http->begin(client, buf)) {
        #elif defined(ESP32)
        if(http->begin(buf)) {
        #endif
            const char* headerKeys[] = {"Retry-After"};
            http->collectHeaders(headerKeys, 1);
            int status = http->GET();

            #if defined(ESP32)
                esp_task_wdt_reset();
            #elif defined(ESP8266)
                ESP.wdtFeed();
            #endif

            if(status == HTTP_CODE_OK) {
                uint8_t content[1024];

                WiFiClient* stream = http->getStreamPtr();

                int size = http->getSize();
                if(size <= 0 || size > (int) sizeof(content)) {
                    http->end();
                    lastError = DATA_PARSE_INCOMPLETE;
                    nextFetchDelayMinutes = 60;
                    #if defined(AMS_REMOTE_DEBUG)
                    if (debugger->isActive(RemoteDebug::ERROR))
                    #endif
                    debugger->printf_P(PSTR("(PriceService) Unexpected size of price response: %d\n"), size);
                    return NULL;
                }

                DataParserContext ctx = {0,0,0,0};
                ctx.length = stream->readBytes(content, size);
                http->end();

                GCMParser gcm(key, auth);
                int8_t gcmRet = gcm.parse(content, ctx);
                if(gcmRet > 0) {
                    AmsPriceV2Header* header = (AmsPriceV2Header*) (content+gcmRet);

                    if(ctx.length < sizeof(AmsPriceV2Header) || ctx.length < sizeof(AmsPriceV2Header) + header->numberOfPoints * (header->differentExportPrices ? 2 : 1) * sizeof(int32_t)) {
                        lastError = DATA_PARSE_INCOMPLETE;
                        nextFetchDelayMinutes = 60;
                        #if defined(AMS_REMOTE_DEBUG)
                        if (debugger->isActive(RemoteDebug::ERROR))
                        #endif
                        debugger->printf_P(PSTR("(PriceService) Price data shorter than its header says\n"));
                        return NULL;
                    }

                    PricesContainer* ret = new PricesContainer(header->source);
                    #if defined(AMS_REMOTE_DEBUG)
                    if (debugger->isActive(RemoteDebug::DEBUG))
                    #endif
                    debugger->printf_P(PSTR("(PriceService) Setting up price container with pt%dm, %dpts, edi: %d\n"), header->resolutionInMinutes, header->numberOfPoints, header->differentExportPrices);

                    ret->setup(header->resolutionInMinutes, header->numberOfPoints, header->differentExportPrices);
                    ret->setCurrency(header->currency);
                    int32_t* points = (int32_t*) &header[1];

                    int32_t intval;
                    for(uint8_t i = 0; i < ret->getNumberOfPoints(); i++) {
                        // To avoid alignment issues on ESP8266, we use memcpy
                        memcpy(&intval, &points[i], sizeof(int32_t));
                        intval = ntohl(intval); // Change byte order before converting to float, to support negative values
                        float value = intval / 10000.0;
                        #if defined(AMS_REMOTE_DEBUG)
                        if (debugger->isActive(RemoteDebug::VERBOSE))
                        #endif
                        debugger->printf_P(PSTR("(PriceService) Import price position and value received: %d :: %.2f\n"), i, value);
                        ret->setPrice(i, value, PRICE_DIRECTION_IMPORT);
                    }
                    if(header->differentExportPrices) {
                        for(uint8_t i = 0; i < ret->getNumberOfPoints(); i++) {
                            // To avoid alignment issues on ESP8266, we use memcpy
                            memcpy(&intval, &points[ret->getNumberOfPoints()+i], sizeof(int32_t));
                            intval = ntohl(intval); // Change byte order before converting to float, to support negative values
                            float value = intval / 10000.0;
                            #if defined(AMS_REMOTE_DEBUG)
                            if (debugger->isActive(RemoteDebug::VERBOSE))
                            #endif
                            debugger->printf_P(PSTR("(PriceService) Export price position and value received: %d :: %.2f\n"), i, value);
                            ret->setPrice(i, value, PRICE_DIRECTION_EXPORT);
                        }
                    }
                    lastError = 0;
                    nextFetchDelayMinutes = 1;
                    return ret;
                } else {
                    lastError = gcmRet;
                    nextFetchDelayMinutes = 60;
                    #if defined(AMS_REMOTE_DEBUG)
                    if (debugger->isActive(RemoteDebug::ERROR))
                    #endif
                    debugger->printf_P(PSTR("(PriceService) Error code while decrypting prices: %d\n"), gcmRet);
                }
            } else {
                lastError = status;
                int retryAfter = http->header("Retry-After").toInt();
                if(retryAfter > 0) {
                    // The hub says when it is worth asking again
                    nextFetchDelayMinutes = min(255, (retryAfter + 59) / 60);
                } else if(status == 429) {
                    nextFetchDelayMinutes = 60;
                } else if(status == 404) {
                    nextFetchDelayMinutes = 15;
                } else {
                    nextFetchDelayMinutes = 5;
                }
                if(status == 425) {
                    // Too early: the prices are not published yet, which is waiting, not a failure
                    lastError = 0;
                }
                #if defined(AMS_REMOTE_DEBUG)
                if (debugger->isActive(RemoteDebug::ERROR))
                #endif
                debugger->printf_P(PSTR("(PriceService) Communication error, returned status: %d\n"), status);
                #if defined(AMS_REMOTE_DEBUG)
                if (debugger->isActive(RemoteDebug::ERROR))
                #endif
                {
                    debugger->printf("%s", http->errorToString(status).c_str());
                    debugger->println();
                }
                #if defined(AMS_REMOTE_DEBUG)
                if (debugger->isActive(RemoteDebug::DEBUG))
                #endif
                debugger->printf("%s", http->getString().c_str());

                http->end();
            }
        }
    }
    return NULL;
}

int16_t PriceService::getLastError() {
    return lastError;
}

std::vector<PriceConfig>& PriceService::getPriceConfig() {
    return this->priceConfig;
}

void PriceService::setPriceConfig(uint8_t index, PriceConfig &priceConfig) {
    dynamicPriceNeedKnown = false;
    stripNonAscii((uint8_t*) priceConfig.name, 32, true);

    if(this->priceConfig.capacity() != index+1)
        this->priceConfig.resize(index+1);
    if(this->priceConfig.size() > index)    
        this->priceConfig[index] = priceConfig;
    else   
        this->priceConfig.push_back(priceConfig);
}

void PriceService::cropPriceConfig(uint8_t size) {
    dynamicPriceNeedKnown = false;
    this->priceConfig.resize(size);
    this->priceConfig.shrink_to_fit();

}

bool PriceService::save() {
    if(!LittleFS.begin()) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("(PriceService) Unable to load LittleFS\n"));
        return false;
    }

    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("(PriceService) Saving price config\n"));

    PriceConfig pc;
    File file = LittleFS.open(FILE_PRICE_CONF, "w");
    uint8_t count = priceConfig.size();
    file.write(count);
    for(uint8_t i = 0; i < count; i++) {
        pc = priceConfig.at(i);
        file.write((uint8_t*) &pc, sizeof(pc));
    }
    file.close();

    return true;
}

bool PriceService::load() {
    if(!LittleFS.begin()) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("(PriceService) Unable to load LittleFS\n"));
        return false;
    }
    if(!LittleFS.exists(FILE_PRICE_CONF)) {
        return false;
    }
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("(PriceService) Loading price config\n"));

    this->priceConfig.clear();

    PriceConfig pc;
    File file = LittleFS.open(FILE_PRICE_CONF, "r");
    uint8_t count = file.read();
    if(count > PRICE_CONFIG_MAX) count = PRICE_CONFIG_MAX;
    for(uint8_t i = 0; i < count; i++) {
        file.readBytes((char*) &pc, sizeof(pc));
        this->priceConfig.push_back(pc);
    }
    file.close();

    return true;
}


bool PriceService::timeIsInPeriod(tmElements_t tm, PriceConfig pc) {
    uint8_t day = 0x01 << ((tm.Wday+5)%7);
    uint32_t hrs = 0x01 << tm.Hour;

    if((pc.days & day) != day) return false;
    if((pc.hours & hrs) != hrs) return false;

    tmElements_t tms;
    tms.Year = tm.Year;
    tms.Month = pc.start_month == 0 || pc.start_month > 12 ? 1 : pc.start_month;
    tms.Day = pc.start_dayofmonth == 0 || pc.start_dayofmonth > 31 ? 1 : pc.start_dayofmonth;
    tms.Hour = 0;
    tms.Minute = 0;
    tms.Second = 0;

    tmElements_t tme;
    tme.Year = tm.Year;
    tme.Month = pc.end_month == 0 || pc.end_month > 12 ? 12 : pc.end_month;
    tme.Day = pc.end_dayofmonth == 0 || pc.end_dayofmonth > 31 ? 31 : pc.end_dayofmonth;
    tme.Hour = 23;
    tme.Minute = 59;
    tme.Second = 59;
    if(makeTime(tms) > makeTime(tme)) {
        if(makeTime(tm) <= makeTime(tme)) {
            tms.Year--;
        } else {
            tme.Year++;
        }
    }

    return makeTime(tms) <= makeTime(tm) && makeTime(tme) >= makeTime(tm);
}

uint8_t PriceService::getCurrentPricePointIndex() {
    time_t ts = time(nullptr);
    return (ts - localMidnightUtc(entsoeTz, ts)) / (getResolutionInMinutes() * SECS_PER_MIN);
}
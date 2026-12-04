/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */

#include "LNG2.h"
#include "Uptime.h"

LNG2::LNG2(AmsData& meterState, const char* payload, uint8_t useMeterType, MeterConfig* meterConfig, DataParserContext &ctx) {
    CosemBasic* h = (CosemBasic*) payload;
    if(h->length == 0x0e && ctx.length >= sizeof(Lng2Data_3p_0e)) {
        apply(meterState);
        meterType = AmsTypeLandisGyr;
        this->packageTimestamp = ctx.timestamp;

        Lng2Data_3p_0e* d = (Lng2Data_3p_0e*) payload;
        this->l1voltage = ntohs(d->u1.data);
        this->l2voltage = ntohs(d->u2.data);
        this->l3voltage = ntohs(d->u3.data);

        this->l1current = ntohs(d->i1.data) / 100.0;
        this->l2current = ntohs(d->i2.data) / 100.0;
        this->l3current = ntohs(d->i3.data) / 100.0;

        this->activeImportPower = ntohl(d->activeImport.data);
        this->activeExportPower = ntohl(d->activeExport.data);
        this->activeImportCounter = ntohl(d->acumulatedImport.data) / 1000.0;
        this->activeExportCounter = ntohl(d->accumulatedExport.data) / 1000.0;

        char str[64];
        uint16_t available = ctx.length - sizeof(*d);
        uint8_t str_len = getString((CosemData*) &d->meterId, str, available < sizeof(str) ? available : sizeof(str) - 1);
        if(str_len > 0) {
            strncpy(this->meterId, str, sizeof(this->meterId) - 1);
        }
        listType = 3;
        lastUpdateMillis = millis64();
    } else if(h->length == 0x0b && ctx.length >= sizeof(Lng2Data_3p_0b)) {
        apply(meterState);
        meterType = AmsTypeLandisGyr;
        this->packageTimestamp = ctx.timestamp;

        Lng2Data_3p_0b* d = (Lng2Data_3p_0b*) payload;
        this->l1voltage = ntohs(d->u1.data);
        this->l2voltage = ntohs(d->u2.data);
        this->l3voltage = ntohs(d->u3.data);

        this->l1current = ntohs(d->i1.data) / 100.0;
        this->l2current = ntohs(d->i2.data) / 100.0;
        this->l3current = ntohs(d->i3.data) / 100.0;

        this->activeImportPower = ntohl(d->activeImport.data);
        this->activeExportPower = ntohl(d->activeExport.data);
        this->activeImportCounter = ntohl(d->acumulatedImport.data) / 1000.0;
        this->activeExportCounter = ntohl(d->accumulatedExport.data) / 1000.0;

        char str[64];
        uint16_t available = ctx.length - sizeof(*d);
        uint8_t str_len = getString((CosemData*) &d->meterId, str, available < sizeof(str) ? available : sizeof(str) - 1);
        if(str_len > 0) {
            strncpy(this->meterId, str, sizeof(this->meterId) - 1);
        }
        listType = 3;
        lastUpdateMillis = millis64();
    }
}

uint8_t LNG2::getString(CosemData* item, char* target, uint8_t maxLength) {
    uint8_t length = item->str.length < maxLength ? item->str.length : maxLength;
    switch(item->base.type) {
        case CosemTypeString:
        case CosemTypeOctetString:
            memcpy(target, item->str.data, length);
            target[length] = 0;
            return length;
    }
    return 0;

}

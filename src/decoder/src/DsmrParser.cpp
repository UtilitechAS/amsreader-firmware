/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */

#include "DsmrParser.h"
#include "crc.h"
#include "hexutils.h"
#include "byteorder.h"

// The encrypted body is binary and can contain '!' followed by a LF by chance,
// so the end of the telegram is only searched for after the body. Returns the
// end of the body from its GCM header, 0 when no GCM body has started, or
// DATA_PARSE_INCOMPLETE until the whole body has arrived.
static int32_t encryptedBodyEnd(const uint8_t* buf, uint16_t length) {
    uint16_t pos = 0;
    while(pos < length && buf[pos] != 0x0D && buf[pos] != 0x0A) pos++;
    while(pos < length && (buf[pos] == 0x0D || buf[pos] == 0x0A)) pos++;
    if(pos >= length) return 0;

    uint8_t systemTitleLength = buf[pos];
    if(systemTitleLength > 8) return 0;
    pos += 1 + systemTitleLength;
    if(pos >= length) return DATA_PARSE_INCOMPLETE;

    // Same length encoding as GCMParser
    uint8_t lengthBytes = 0;
    if(buf[pos] == 0x81) lengthBytes = 1;
    else if(buf[pos] == 0x82) lengthBytes = 2;
    else if(buf[pos] == 0x84) lengthBytes = 4;
    uint32_t bodyLength = buf[pos++];
    if(lengthBytes > 0) {
        if(pos + lengthBytes > length) return DATA_PARSE_INCOMPLETE;
        bodyLength = 0;
        for(uint8_t i = 0; i < lengthBytes; i++) bodyLength = (bodyLength << 8) | buf[pos++];
    }
    if(bodyLength > (uint32_t)(length - pos)) return DATA_PARSE_INCOMPLETE;
    return pos + bodyLength;
}

// verified indicates that this data was encapsulated in something else, so we know this has the correct size etc
int8_t DSMRParser::parse(uint8_t *buf, DataParserContext &ctx, bool verified, Print* debugger) {
    uint16_t lenBefore = ctx.length;
    uint16_t crcPos = 0;
    bool reachedEnd = verified;
    int32_t bodyEnd = 0;
    if(gcmParser != NULL && !verified && ctx.length > 0 && buf[0] == '/') {
        bodyEnd = encryptedBodyEnd(buf, ctx.length);
        if(bodyEnd < 0) return DATA_PARSE_INCOMPLETE;
    }
    for(uint16_t pos = 0; pos < ctx.length; pos++) {
        uint8_t b = *(buf+pos);
        if(pos == 0 && b != '/') return DATA_PARSE_BOUNDARY_FLAG_MISSING;
        if(pos < bodyEnd) continue;
        if(pos > 0 && b == '!') crcPos = pos+1;
        // End of telegram is the first LF after the CRC line. Accept both
        // CRLF (\r\n, the P1 standard) and bare LF (\n) line endings.
        if(crcPos > 0 && b == 0x0A) {
            reachedEnd = true;
            ctx.length = pos;
            break;
        }
    }
    if(!reachedEnd) return DATA_PARSE_INCOMPLETE;
    // Terminate in place of the LF, which can be the last byte received
    buf[ctx.length] = '\0';

    // If we expect data to be encrypted and it was not previously verified, decrypt content
    if(gcmParser != NULL && !verified) {
        uint8_t* ptr = (uint8_t*) buf;
        while(*ptr != 0x0D && *ptr != 0x0A && *ptr != '\0') ptr++;
        while(*ptr == 0x0D || *ptr == 0x0A) ptr++;
        uint16_t pos = ptr-buf;
        if(pos >= crcPos) return DATA_PARSE_FAIL;
        DataParserContext gcmCtx = {
            DATA_TAG_GCM,
            crcPos - pos - 1,
            ctx.timestamp
        };
        if(debugger != NULL) {
            debugger->printf("DSMR wants to decrypt at position %lu, length: %d, payload:\n", pos, gcmCtx.length);
            debugPrint(ptr, 0, gcmCtx.length, debugger);
        }
        int8_t gcmRet = gcmParser->parse(ptr, gcmCtx, false);
        if(gcmRet < 0) {
            if(debugger != NULL) {
                debugger->printf(" - Failed! (%d)\n", gcmRet);
            }
            return gcmRet;
        } else {
            if(debugger != NULL) {
                debugger->printf(" - Success! (%d)\n", gcmRet);
            }
            ptr += gcmRet;
            for(uint16_t i = 0; i < gcmCtx.length; i++) {
                buf[pos++] = ptr[i];
            }
            ptr = buf + crcPos - 1;
            crcPos = pos + 1;
            while(*ptr != '\0') {
                ctx.length = pos;
                buf[pos++] = *(ptr++);
            }
            while(pos < lenBefore) {
                buf[pos++] = '\0';
            }
        }
    } else if(crcPos > 0) {
	    crc_calc = crc16(buf, crcPos);
        crc = 0x0000;
        fromHex((uint8_t*) &crc, (const char*)(buf+crcPos), 2);
        crc = ntohs(crc);

        if(crc > 0 && crc != crc_calc) {
            if(debugger != NULL) {
                debugger->printf("CRC incorrrect, %04X != %04X at position %lu\n", crc, crc_calc, crcPos);
            }
            return DATA_PARSE_FOOTER_CHECKSUM_ERROR;
        }
    }
    return DATA_PARSE_OK;
}

uint16_t DSMRParser::getCrc() {
    return crc;
}
uint16_t DSMRParser::getCrcCalc() {
    return crc_calc;
}
/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */

#ifndef _HDLCPARSER_H
#define _HDLCPARSER_H

#include <stdint.h>
#include <stddef.h>
#include "DataParser.h"

#define HDLC_FLAG 0x7E

typedef struct HDLCHeader {
	uint8_t  flag;
	uint16_t format;
} __attribute__((packed)) HDLCHeader;

typedef struct HDLCFooter {
	uint16_t fcs;
	uint8_t flag;
} __attribute__((packed)) HDLCFooter;

typedef struct HDLC3CtrlHcs {
    uint8_t control;
    uint16_t hcs;
} __attribute__((packed)) HDLC3CtrlHcs;

class HDLCParser {
public:
    // capacity is the number of bytes buf can hold for reassembled segments
    int8_t parse(uint8_t *buf, DataParserContext &ctx, uint16_t capacity);

private:
    uint8_t lastSequenceNumber = 0;
    uint16_t pos = 0;
    uint8_t *buf  = NULL;
};

#endif

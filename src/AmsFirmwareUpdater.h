/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */
#pragma once
#include <stdint.h>
#include <Print.h>
#include "HwTools.h"
#include "AmsData.h"
#include "AmsConfiguration.h"

#if defined(ESP32)
    #include "esp_flash_partitions.h"
    #include "LittleFS.h"
    #include "WiFi.h"
    #include "HTTPClient.h"

    #define AMS_PARTITION_TABLE_OFFSET 0x8000
    #define AMS_PARTITION_APP0_OFFSET 0x10000
    #define AMS_PARTITION_APP_SIZE 0x1D0000
    #define AMS_PARTITION_MIN_SPIFFS_SIZE 0x20000
    #define AMS_PARTITION_MAX_ENTRIES 10
    #define AMS_PARTITION_COREDUMP_SIZE 0x10000
#elif defined(ESP8266)
	#include <ESP8266HTTPClient.h>

    // A sketch (eboot + app) can occupy at most the first 1 MB of flash. New firmware is staged
    // in the next 1 MB, so it never overlaps the running firmware, and copied to 0x0 by eboot.
    #define AMS_FLASH_OTA_START 0x100000
    #define AMS_FLASH_MAX_SKETCH_SIZE 0x100000
#endif

#if defined(AMS_REMOTE_DEBUG)
#include "RemoteDebug.h"
#endif

#define AMS_UPDATE_ERR_OK 0
#define AMS_UPDATE_ERR_DETAILS 1
#define AMS_UPDATE_ERR_FETCH 2
#define AMS_UPDATE_ERR_ERASE 3
#define AMS_UPDATE_ERR_WRITE 4
#define AMS_UPDATE_ERR_READ 5
#define AMS_UPDATE_ERR_MD5 6
#define AMS_UPDATE_ERR_ACTIVATE 7
#define AMS_UPDATE_ERR_TOO_LARGE 8
#define AMS_UPDATE_ERR_ABORTED 9
#define AMS_UPDATE_ERR_REBOOT 64
#define AMS_UPDATE_ERR_SUCCESS_SIGNAL 122
#define AMS_UPDATE_ERR_SUCCESS_CONFIRMED 123

#define UPDATE_BUF_SIZE 4096
#define UPDATE_MAX_BLOCK_RETRY 25
#define UPDATE_MAX_REBOOT_RETRY 12

class AmsFirmwareUpdater {
public:
    #if defined(AMS_REMOTE_DEBUG)
    AmsFirmwareUpdater(RemoteDebug* debugger, HwTools* hw, AmsData* meterState);
    #else
    AmsFirmwareUpdater(Print* debugger, HwTools* hw, AmsData* meterState);
    #endif
    bool relocateOrRepartitionIfNecessary();
    void loop();

    char* getNextVersion();
    bool setTargetVersion(const char* version);
    void getUpgradeInformation(UpgradeInformation&);
    float getProgress();
    bool activateDownloadedFirmware();

    void setUpgradeInformation(UpgradeInformation&);
    bool isUpgradeInformationChanged();
    void ackUpgradeInformationChanged();

    void setFirmwareChannel(uint8_t channel) {
        if(firmwareChannel != channel) {
            firmwareChannel = channel;
            lastVersionCheck = 0;
        }
    }

    bool startFirmwareUpload(uint32_t size, const char* version);
    bool addFirmwareUploadChunk(uint8_t* buf, size_t length);
    bool completeFirmwareUpload(uint32_t size);
    void abortFirmwareUpload();

    int8_t getErrorCode() { return updateStatus.errorCode; }
    uint32_t getMaxFirmwareSize();

private:
    #if defined(ESP8266)
		char chipType[10] = "esp8266";
	#elif defined(CONFIG_IDF_TARGET_ESP32S2)
		char chipType[10] = "esp32s2";
	#elif defined(CONFIG_IDF_TARGET_ESP32S3)
		char chipType[10] = "esp32s3";
	#elif defined(CONFIG_IDF_TARGET_ESP32C3)
		char chipType[10] = "esp32c3";
	#elif defined(ESP32)
		#if defined(CONFIG_FREERTOS_UNICORE)
			char chipType[10] = "esp32solo";
		#else
			char chipType[10] = "esp32";
		#endif
	#endif

    #if defined(AMS_REMOTE_DEBUG)
    RemoteDebug* debugger;
    #else
    Print* debugger;
    #endif
    HwTools* hw;
    AmsData* meterState;

    bool updateStatusChanged = false;
    UpgradeInformation updateStatus = {"","",0,0,0,0,0};
    uint16_t lastSaveBlocksWritten = 0;
    String md5;
    String chunkMd5;

    uint32_t lastVersionCheck = 0;
    uint8_t firmwareChannel;
    bool autoUpgrade;
    char nextVersion[17];

    void getChannelName(char * buffer);

    bool fetchNextVersion();
    bool fetchVersionDetails();
    bool fetchFirmwareChunk(HTTPClient& http);
    bool writeBufferToFlash();
    bool verifyChecksum();
    bool activateNewFirmware();
    bool writeUpdateStatus();
    bool isFlashReadyForNextUpdateVersion(uint32_t size);
    void setError(int8_t errorCode);
    bool allocateBuffer();

    uint8_t* buf = NULL;
    uint16_t bufPos = 0;

    #if defined(ESP32)
    uint8_t readPartitionTable(esp_partition_info_t* parts, uint8_t max);
    void logPartitionTable(const esp_partition_info_t* parts, uint8_t count);
    bool copyData(const esp_partition_info_t* src, esp_partition_info_t* dst, bool eraseFirst=true);
    bool copyFile(fs::LittleFSFS* src, fs::LittleFSFS* dst, const char* filename);
    uint8_t* extractFileData(const char* filename, size_t& size);
    void saveFileData(const char* filename, uint8_t* data, size_t size);

    bool relocateAppToFirst(const esp_partition_t* active, const esp_partition_info_t* parts, uint8_t count);
    bool findPartition(const char* label, const esp_partition_info_t* parts, uint8_t count, esp_partition_info_t* info);

    bool hasLargeEnoughAppPartitions(const esp_partition_info_t* parts, uint8_t count);
    bool canMigratePartitionTable(const esp_partition_info_t* parts, uint8_t count);
    bool getCoredumpPartition(const esp_partition_info_t* parts, uint8_t count, esp_partition_info_t* coredump);
    bool hasCoredumpPartition(const esp_partition_info_t* parts, uint8_t count);
    bool hasTwoSpiffs(const esp_partition_info_t* parts, uint8_t count);
    bool spiffsOnCorrectLocation(const esp_partition_info_t* parts, uint8_t count);
    bool hasFiles();

    bool isPartitionTableSane(const esp_partition_info_t* parts, uint8_t count);
    bool writePartitionTable(const esp_partition_info_t* parts, uint8_t count);
    bool writePartitionTableWithSpiffsAtOldAndApp1(const esp_partition_info_t* parts, uint8_t count);
    bool writePartitionTableWithSpiffsAtApp1AndNew(const esp_partition_info_t* parts, uint8_t count);
    bool writePartitionTableFinal(const esp_partition_info_t* parts, uint8_t count);

    bool moveLittleFsFromOldToApp1();
    bool moveLittleFsFromApp1ToNew();
    #elif defined(ESP8266)
    uintptr_t getFirmwareUpdateStart();
    #endif
};

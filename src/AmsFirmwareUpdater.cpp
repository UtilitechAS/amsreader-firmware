/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */
#include "AmsFirmwareUpdater.h"
#include "AmsStorage.h"
#include "FirmwareVersion.h"
#include "MD5Builder.h"

#if defined(ESP32)
#include "esp_ota_ops.h"
#include "esp_littlefs.h"
#include "driver/spi_common.h"
#include "esp_flash_spi_init.h"
#elif defined(ESP8266)
#include "flash_hal.h"
#include "eboot_command.h"
#endif

#if defined(AMS_REMOTE_DEBUG)
#define UPDATER_LOG(level, ...) do { if(debugger->isActive(RemoteDebug::level)) debugger->printf_P(__VA_ARGS__); } while(0)
#else
#define UPDATER_LOG(level, ...) do { debugger->printf_P(__VA_ARGS__); } while(0)
#endif

#if defined(AMS_REMOTE_DEBUG)
AmsFirmwareUpdater::AmsFirmwareUpdater(RemoteDebug* debugger, HwTools* hw, AmsData* meterState) {
#else
AmsFirmwareUpdater::AmsFirmwareUpdater(Print* debugger, HwTools* hw, AmsData* meterState) {
#endif
this->debugger = debugger;
    this->hw = hw;
    this->meterState = meterState;
    memset(nextVersion, 0, sizeof(nextVersion));
    firmwareChannel = 0;
    autoUpgrade = false;
}

char* AmsFirmwareUpdater::getNextVersion() {
    return nextVersion;
}

bool AmsFirmwareUpdater::setTargetVersion(const char* version) {
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("Preparing upgrade to %s\n"), version);

    if(strcmp(version, FirmwareVersion::VersionString) == 0) {
        memset(updateStatus.toVersion, 0, sizeof(updateStatus.toVersion));
        return false;
    }
    if(strcmp(version, updateStatus.toVersion) == 0 && updateStatus.errorCode == AMS_UPDATE_ERR_OK) {
        return true;
    }
    strlcpy(updateStatus.fromVersion, FirmwareVersion::VersionString, sizeof(updateStatus.fromVersion));
    strlcpy(updateStatus.toVersion, version, sizeof(updateStatus.toVersion));
    updateStatus.size = 0;
    updateStatus.retry_count = 0;
    updateStatus.block_position = 0;
    updateStatus.errorCode = AMS_UPDATE_ERR_OK;
    updateStatus.reboot_count = 0;

    if(!allocateBuffer()) return false;
    memset(buf, 0, UPDATE_BUF_SIZE);
    bufPos = 0;

    return true;
}

bool AmsFirmwareUpdater::allocateBuffer() {
    if(buf == NULL) buf = (uint8_t*) malloc(UPDATE_BUF_SIZE);
    if(buf == NULL) {
        UPDATER_LOG(ERROR, PSTR("Unable to allocate %d bytes for firmware buffer\n"), UPDATE_BUF_SIZE);
        return false;
    }
    return true;
}

void AmsFirmwareUpdater::setError(int8_t errorCode) {
    updateStatus.errorCode = errorCode;
    updateStatusChanged = true; // Persist and publish the failure, so the UI and MQTT stop showing progress
}

void AmsFirmwareUpdater::getUpgradeInformation(UpgradeInformation& upinfo) {
    memcpy(&upinfo, &updateStatus, sizeof(upinfo));
}

void AmsFirmwareUpdater::setUpgradeInformation(UpgradeInformation& upinfo) {
    memcpy(&updateStatus, &upinfo, sizeof(updateStatus));
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("Upgrade status information updated\n"));
    if(strlen(updateStatus.toVersion) > 0 && updateStatus.size > 0 && updateStatus.block_position * UPDATE_BUF_SIZE < updateStatus.size) {
        if(updateStatus.errorCode == AMS_UPDATE_ERR_TOO_LARGE) {
            return; // Retrying will not make it fit
        }
        if(strcmp(updateStatus.fromVersion, FirmwareVersion::VersionString) != 0) {
            // The blocks written so far were placed by other firmware, which may stage the image elsewhere
            UPDATER_LOG(WARNING, PSTR("Upgrade to %s was started by %s, restarting download\n"), updateStatus.toVersion, updateStatus.fromVersion);
            strlcpy(updateStatus.fromVersion, FirmwareVersion::VersionString, sizeof(updateStatus.fromVersion));
            updateStatus.block_position = 0;
            updateStatus.retry_count = 0;
        }
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("Resuming uprade to %s\n"), updateStatus.toVersion);

        if(updateStatus.reboot_count++ < UPDATE_MAX_REBOOT_RETRY) {
            updateStatus.errorCode = AMS_UPDATE_ERR_OK;
        } else {
            updateStatus.errorCode = AMS_UPDATE_ERR_REBOOT;
        }
        updateStatusChanged = true;
    }
}

bool AmsFirmwareUpdater::isUpgradeInformationChanged() {
    return updateStatusChanged;
}

void AmsFirmwareUpdater::ackUpgradeInformationChanged() {
    updateStatusChanged = false;
}

float AmsFirmwareUpdater::getProgress() {
    // Only an upgrade that is still running has progress. A failed one must not look like it is in progress forever.
    if(strlen(updateStatus.toVersion) == 0 || updateStatus.size == 0 || updateStatus.errorCode != AMS_UPDATE_ERR_OK) return -1.0;
    return min((float) 100.0, ((((float) updateStatus.block_position) * UPDATE_BUF_SIZE) / updateStatus.size) * 100);
}

void AmsFirmwareUpdater::loop() {
    if(millis() < 30000) {
        // Wait 30 seconds before starting upgrade. This allows the device to deal with other tasks first
        // It will also allow BUS powered devices to reach a stable voltage so that hw->isVoltageOptimal will behave properly
        return; 
    }
    if(strlen(updateStatus.toVersion) > 0 && updateStatus.errorCode == AMS_UPDATE_ERR_OK) {
        if(!hw->isVoltageOptimal(0.1)) {
            writeUpdateStatus();
            return;
        }

        unsigned long start = 0, end = 0;

        if(!allocateBuffer()) return;
        if(updateStatus.size == 0) {
            start = millis();
            if(!fetchVersionDetails()) {
                setError(AMS_UPDATE_ERR_DETAILS);
                return;
            }
            end = millis();
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::DEBUG))
            #endif
            debugger->printf_P(PSTR("fetch details took %lums\n"), end-start);
            if(updateStatus.size == 0) {
                UPDATER_LOG(ERROR, PSTR("Server did not report the size of %s\n"), updateStatus.toVersion);
                setError(AMS_UPDATE_ERR_DETAILS);
                return;
            }
            if(!isFlashReadyForNextUpdateVersion(updateStatus.size)) {
                setError(AMS_UPDATE_ERR_TOO_LARGE);
                return;
            }
            updateStatus.retry_count = 0;
            updateStatus.block_position = 0;
            updateStatus.errorCode = AMS_UPDATE_ERR_OK;
        } else if(updateStatus.block_position * UPDATE_BUF_SIZE < updateStatus.size) {
            // One request per block: the hub sends exactly one block and an MD5 of it, so each block
            // can be checked before it is written
            HTTPClient http;
            start = millis();
            bool ok = fetchFirmwareChunk(http);
            if(ok) {
                uint32_t expected = min((uint32_t) UPDATE_BUF_SIZE, updateStatus.size - (updateStatus.block_position * UPDATE_BUF_SIZE));
                memset(buf, 0, UPDATE_BUF_SIZE);
                size_t bytes = http.getStreamPtr()->readBytes(buf, expected);
                if(bytes != expected) {
                    UPDATER_LOG(WARNING, PSTR("Short read of block %d: %lu of %lu bytes\n"), updateStatus.block_position, bytes, expected);
                    ok = false;
                } else if(!chunkMd5.isEmpty()) {
                    MD5Builder blockMd5;
                    blockMd5.begin();
                    blockMd5.add(buf, bytes);
                    blockMd5.calculate();
                    if(!chunkMd5.equalsIgnoreCase(blockMd5.toString())) {
                        UPDATER_LOG(WARNING, PSTR("Block %d has MD5 %s, expected %s\n"), updateStatus.block_position, blockMd5.toString().c_str(), chunkMd5.c_str());
                        ok = false;
                    }
                }
            }
            http.end();
            end = millis();
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::DEBUG))
            #endif
            debugger->printf_P(PSTR("fetch chunk took %lums\n"), end-start);

            if(!ok) {
                if(updateStatus.retry_count++ > UPDATE_MAX_BLOCK_RETRY) {
                    setError(AMS_UPDATE_ERR_FETCH);
                }
                writeUpdateStatus();
                return;
            }
            updateStatus.retry_count = 0;

            start = millis();
            if(!writeBufferToFlash()) {
                return; // writeBufferToFlash has set the error
            }
            end = millis();
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::DEBUG))
            #endif
            debugger->printf_P(PSTR("write buffer took %lums\n"), end-start);

            if(!hw->isVoltageOptimal(0.2)) {
                writeUpdateStatus();
            }
        } else if(updateStatus.block_position * UPDATE_BUF_SIZE >= updateStatus.size) {
            if(!completeFirmwareUpload(updateStatus.size)) return;
            updateStatus.errorCode = AMS_UPDATE_ERR_SUCCESS_SIGNAL;
            updateStatusChanged = true;
        }
    } else {
        uint32_t seconds = millis() / 1000.0;
        if((lastVersionCheck == 0 && seconds > 20) || seconds - lastVersionCheck > 86400) {
            fetchNextVersion();
            lastVersionCheck = seconds;
        }
    }
}

void AmsFirmwareUpdater::getChannelName(char * buffer) {
    switch(firmwareChannel) {
        case FIRMWARE_CHANNEL_EARLY:
            strcpy(buffer, PSTR("early"));
            break;
        case FIRMWARE_CHANNEL_RC:
            strcpy(buffer, PSTR("rc"));
            break;
        case FIRMWARE_CHANNEL_SNAPSHOT:
            strcpy(buffer, PSTR("snapshot"));
            break;  
        default:
            strcpy(buffer, PSTR("stable"));
            break;
    }
}

bool AmsFirmwareUpdater::fetchNextVersion() {
    HTTPClient http;
    const char * headerkeys[] = { "x-version" };
    http.collectHeaders(headerkeys, 1);

    char channel[10] = "";
    getChannelName(channel);

    char url[128];
    snprintf_P(url, 128, PSTR("http://hub.amsleser.no/hub/firmware/%s/%s/next"), chipType, channel);
    #if defined(ESP8266)
    WiFiClient client;
    client.setTimeout(5000);
    if(http.begin(client, url)) {
    #elif defined(ESP32)
    if(http.begin(url)) {
    #endif
        http.useHTTP10(true);
        http.setTimeout(30000);
        http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
        http.setUserAgent("AMS-Firmware-Updater");
        http.addHeader(F("Cache-Control"), "no-cache");
        http.addHeader(F("x-AMS-version"), FirmwareVersion::VersionString);
        http.addHeader(F("x-AMS-STA-MAC"), WiFi.macAddress());
        http.addHeader(F("x-AMS-AP-MAC"), WiFi.softAPmacAddress());
        http.addHeader(F("x-AMS-chip-size"), String(ESP.getFlashChipSize()));
		http.addHeader(F("x-AMS-board-type"), String(hw->getBoardType(), 10));
		if(meterState->getMeterType() != AmsTypeAutodetect) {
			http.addHeader(F("x-AMS-meter-mfg"), String(meterState->getMeterType(), 10));
		}
		if(!meterState->getMeterModel().isEmpty()) {
			http.addHeader(F("x-AMS-meter-model"), meterState->getMeterModel());
		}
        int status = http.GET();
        if(status == 204) {
            String nextVersion = http.header("x-version");
            strlcpy(this->nextVersion, nextVersion.c_str(), sizeof(this->nextVersion));
            if(autoUpgrade && strcmp(updateStatus.toVersion, this->nextVersion) != 0) {
                strlcpy(updateStatus.toVersion, this->nextVersion, sizeof(updateStatus.toVersion));
                updateStatus.size = 0;
            }
            http.end();
            return strlen(this->nextVersion) > 0;
        } else if(status == 200) {
            memset(this->nextVersion, 0, sizeof(this->nextVersion));
        }
        http.end();
    }
    return false;
}

bool AmsFirmwareUpdater::fetchVersionDetails() {
    HTTPClient http;
    const char * headerkeys[] = { "x-size" };
    http.collectHeaders(headerkeys, 1);

    char channel[10] = "";
    getChannelName(channel);

    char url[128];
    snprintf_P(url, 128, PSTR("http://hub.amsleser.no/hub/firmware/%s/%s/%s/details"), chipType, channel, updateStatus.toVersion);
    #if defined(ESP8266)
    WiFiClient client;
    client.setTimeout(5000);
    if(http.begin(client, url)) {
    #elif defined(ESP32)
    if(http.begin(url)) {
    #endif
        http.useHTTP10(true);
        http.setTimeout(30000);
        http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
        http.setUserAgent("AMS-Firmware-Updater");
        http.addHeader(F("Cache-Control"), "no-cache");
        http.addHeader(F("x-AMS-STA-MAC"), WiFi.macAddress());
        http.addHeader(F("x-AMS-AP-MAC"), WiFi.softAPmacAddress());
        http.addHeader(F("x-AMS-free-space"), String(ESP.getFreeSketchSpace()));
        http.addHeader(F("x-AMS-sketch-size"), String(ESP.getSketchSize()));
        String sketchMD5 = ESP.getSketchMD5();
        if(!sketchMD5.isEmpty()) {
            http.addHeader(F("x-AMS-sketch-md5"), sketchMD5);
        }
        http.addHeader(F("x-AMS-chip-size"), String(ESP.getFlashChipSize()));
        http.addHeader(F("x-AMS-sdk-version"), ESP.getSdkVersion());
        http.addHeader(F("x-AMS-mode"), "sketch");
        http.addHeader(F("x-AMS-version"), FirmwareVersion::VersionString);
		http.addHeader(F("x-AMS-board-type"), String(hw->getBoardType(), 10));
		if(meterState->getMeterType() != AmsTypeAutodetect) {
			http.addHeader(F("x-AMS-meter-mfg"), String(meterState->getMeterType(), 10));
		}
		if(!meterState->getMeterModel().isEmpty()) {
			http.addHeader(F("x-AMS-meter-model"), meterState->getMeterModel());
		}
        int status = http.GET();
        if(status == 204) {
            String size = http.header("x-size");
            updateStatus.size = size.toInt();
            http.end();
            return true;
        }
        http.end();
    }
    return false;
}

bool AmsFirmwareUpdater::fetchFirmwareChunk(HTTPClient& http) {
    const char * headerkeys[] = { "x-MD5", "x-Chunk-MD5" };
    http.collectHeaders(headerkeys, 2);

    uint32_t start = updateStatus.block_position * UPDATE_BUF_SIZE;
    uint32_t end = start + (UPDATE_BUF_SIZE * 1);
    char range[24];
    snprintf_P(range, 24, PSTR("bytes=%lu-%lu"), start, end);

    char channel[10] = "";
    getChannelName(channel);

    char url[128];
    snprintf_P(url, 128, PSTR("http://hub.amsleser.no/hub/firmware/%s/%s/%s/chunk"), chipType, channel, updateStatus.toVersion);
    #if defined(ESP8266)
    WiFiClient client;
    client.setTimeout(5000);
    if(http.begin(client, url)) {
    #elif defined(ESP32)
    if(http.begin(url)) {
    #endif
        http.useHTTP10(true);
        http.setTimeout(30000);
        http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
        http.setUserAgent("AMS-Firmware-Updater");
        http.addHeader(F("Cache-Control"), "no-cache");
        http.addHeader(F("x-AMS-version"), FirmwareVersion::VersionString);
        http.addHeader(F("Range"), range);
        int status = http.GET();
        if(status == 206) {
            this->md5 = http.header("x-MD5");
            this->chunkMd5 = http.header("x-Chunk-MD5");
            return true;
        }
        UPDATER_LOG(WARNING, PSTR("Fetching block %d of %s failed with HTTP %d\n"), updateStatus.block_position, updateStatus.toVersion, status);
    }
    return false;
}

bool AmsFirmwareUpdater::writeUpdateStatus() {
    if(updateStatus.block_position - lastSaveBlocksWritten > 32) {
        updateStatusChanged = true;
        lastSaveBlocksWritten = updateStatus.block_position;
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("Writing update status to EEPROM at block %d\n"), updateStatus.block_position);
        return true;
    }
    return false;
}

bool AmsFirmwareUpdater::startFirmwareUpload(uint32_t size, const char* version) {
    if(!setTargetVersion(version)) {
        return false;
    }
    // setTargetVersion keeps the state of an unfinished upgrade to the same version; an upload always starts over
    updateStatus.size = size;
    updateStatus.block_position = 0;
    updateStatus.retry_count = 0;
    updateStatus.reboot_count = 0;
    updateStatus.errorCode = AMS_UPDATE_ERR_OK;
    bufPos = 0;
    lastSaveBlocksWritten = 0;
    md5 = F("unknown");

    if(!isFlashReadyForNextUpdateVersion(size)) {
        setError(AMS_UPDATE_ERR_TOO_LARGE);
        return false;
    }
    return true;
}

bool AmsFirmwareUpdater::addFirmwareUploadChunk(uint8_t* buf, size_t length) {
    if(this->buf == NULL || updateStatus.errorCode != AMS_UPDATE_ERR_OK) {
        return false;
    }
    for(size_t i = 0; i < length; i++) {
        this->buf[bufPos++] = buf[i];
        if(bufPos == UPDATE_BUF_SIZE) {
            if(!writeBufferToFlash()) {
                UPDATER_LOG(ERROR, PSTR("Unable to write to flash\n"));
                return false;
            }
            bufPos = 0;
            memset(this->buf, 0, UPDATE_BUF_SIZE);
        }
    }
    return true;
}

bool AmsFirmwareUpdater::completeFirmwareUpload(uint32_t size) {
    UPDATER_LOG(INFO, PSTR("Firmware write complete\n"));

    if(bufPos > 0) {
        bool written = writeBufferToFlash();
        bufPos = 0;
        if(!written) {
            return false; // writeBufferToFlash has set the error
        }
    }

    if(updateStatus.size == 0) {
        updateStatus.size = size;
    } else if(size > 0 && updateStatus.size != size) {
        UPDATER_LOG(WARNING, PSTR("Expected size %lu is different from actual size %lu!\n"), updateStatus.size, size);
    }
    if(updateStatus.size == 0 || (uint32_t) updateStatus.block_position * UPDATE_BUF_SIZE < updateStatus.size) {
        UPDATER_LOG(ERROR, PSTR("Only %lu of %lu bytes were written\n"), (uint32_t) updateStatus.block_position * UPDATE_BUF_SIZE, updateStatus.size);
        setError(AMS_UPDATE_ERR_WRITE);
        return false;
    }

    if(md5.equals(F("unknown"))) {
        UPDATER_LOG(INFO, PSTR("No MD5, skipping verification\n"));
    } else if(verifyChecksum()) {
        UPDATER_LOG(INFO, PSTR("MD5 verified!\n"));
    } else {
        if(updateStatus.errorCode == AMS_UPDATE_ERR_OK) {
            setError(AMS_UPDATE_ERR_MD5);
        }
        return false;
    }

    if(!activateNewFirmware()) {
        setError(AMS_UPDATE_ERR_ACTIVATE);
        return false;
    }
    updateStatus.errorCode = AMS_UPDATE_ERR_SUCCESS_CONFIRMED;
    updateStatusChanged = true;
    return true;
}

void AmsFirmwareUpdater::abortFirmwareUpload() {
    UPDATER_LOG(WARNING, PSTR("Firmware upload was aborted after %d blocks\n"), updateStatus.block_position);
    bufPos = 0;
    if(updateStatus.errorCode == AMS_UPDATE_ERR_OK) {
        setError(AMS_UPDATE_ERR_ABORTED);
    }
}

#if defined(ESP32)
uint32_t AmsFirmwareUpdater::getMaxFirmwareSize() {
    const esp_partition_t* partition = esp_ota_get_next_update_partition(NULL);
    return partition == NULL ? 0 : partition->size;
}

bool AmsFirmwareUpdater::isFlashReadyForNextUpdateVersion(uint32_t size) {
    uint32_t max = getMaxFirmwareSize();
    if(max == 0) {
        UPDATER_LOG(ERROR, PSTR("No partition available for firmware upgrade\n"));
        return false;
    }
    if(size > max) {
        UPDATER_LOG(ERROR, PSTR("Firmware of %lu bytes does not fit in the update partition of %lu bytes\n"), size, max);
        return false;
    }
    return true;
}

bool AmsFirmwareUpdater::writeBufferToFlash() {
    uint32_t offset = updateStatus.block_position * UPDATE_BUF_SIZE;
    const esp_partition_t* partition = esp_ota_get_next_update_partition(NULL);
    if(partition == NULL || offset + UPDATE_BUF_SIZE > partition->size) {
        // Partitions are a multiple of the block size, so this only triggers when the image is larger than the partition
        UPDATER_LOG(ERROR, PSTR("Firmware does not fit in the update partition of %lu bytes\n"), partition == NULL ? 0 : partition->size);
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        {
            esp_partition_info_t parts[AMS_PARTITION_MAX_ENTRIES];
            logPartitionTable(parts, readPartitionTable(parts, AMS_PARTITION_MAX_ENTRIES));
        }
        setError(AMS_UPDATE_ERR_TOO_LARGE);
        return false;
    }
    esp_err_t eraseErr = esp_partition_erase_range(partition, offset, UPDATE_BUF_SIZE);
    if(eraseErr != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("esp_partition_erase_range(%s, %lu, %lu) failed with %d\n"), partition->label, offset, UPDATE_BUF_SIZE, eraseErr);
        setError(AMS_UPDATE_ERR_ERASE);
        return false;
    }
    esp_err_t writeErr = esp_partition_write(partition, offset, buf, UPDATE_BUF_SIZE);
    if(writeErr != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("esp_partition_write(%s, %lu, buf, %lu) failed with %d\n"), partition->label, offset, UPDATE_BUF_SIZE, writeErr);
        setError(AMS_UPDATE_ERR_WRITE);
        return false;
    }
    updateStatus.block_position++;
    return true;
}

bool AmsFirmwareUpdater::activateNewFirmware() {
    const esp_partition_t* partition = esp_ota_get_next_update_partition(NULL);
    if(partition == NULL) {
        UPDATER_LOG(ERROR, PSTR("No partition to activate\n"));
        return false;
    }
    // Also validates the image, so an incomplete or corrupt image fails here
    esp_err_t ret = esp_ota_set_boot_partition(partition);
    if(ret != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to activate firmware in %s (%s)\n"), partition->label, esp_err_to_name(ret));
        return false;
    }
    return true;
}

/*
 * Old devices have the Arduino default partition table, with 0x140000 byte app partitions. Firmware
 * outgrows that, so they are migrated to app partitions of AMS_PARTITION_APP_SIZE, one step per boot:
 *
 *   1. Running from app1: copy the app to app0 and boot from there.
 *   2. Files to keep: app1 becomes "tmpfs" and the old LittleFS "oldfs".
 *   3. Files are copied from oldfs to tmpfs; a "dummy" partition covers the rest of the old area and
 *      "newfs" is placed where LittleFS will end up.
 *   4. Files are copied from tmpfs to newfs, and the final table is written.
 *
 * Without files to keep, step 4 follows step 1 directly. The device does not boot without a valid
 * table, so every table is checked before it is written, written in one go and read back.
 *
 * Firmware up to early v2.2.x was flashed with a table without coredump, where LittleFS runs to the
 * end of flash. Those get a coredump partition at the end of the old LittleFS once its files are
 * copied away (step 3), or in step 4 when there are no files to keep, so they end up with the same
 * layout as devices that had one.
 */
bool AmsFirmwareUpdater::relocateOrRepartitionIfNecessary() {
    const esp_partition_t* active = esp_ota_get_running_partition();
    UPDATER_LOG(INFO, PSTR("Firmware currently running from %s\n"), active->label);
    if(active->type != ESP_PARTITION_TYPE_APP) {
        UPDATER_LOG(ERROR, PSTR("Not running on APP partition?!\n"));
        return false;
    }

    esp_partition_info_t parts[AMS_PARTITION_MAX_ENTRIES];
    uint8_t count = readPartitionTable(parts, AMS_PARTITION_MAX_ENTRIES);
    if(count == 0) {
        UPDATER_LOG(ERROR, PSTR("Unable to read the partition table\n"));
        return false;
    }

    bool changed;
    if(hasTwoSpiffs(parts, count)) {
        UPDATER_LOG(INFO, PSTR("Continuing partition table migration\n"));
        if(!allocateBuffer()) return false;
        if(spiffsOnCorrectLocation(parts, count)) {
            if(!moveLittleFsFromApp1ToNew()) {
                UPDATER_LOG(WARNING, PSTR("Files could not be moved to the new LittleFS\n"));
            }
            changed = writePartitionTableFinal(parts, count);
        } else {
            if(!moveLittleFsFromOldToApp1()) {
                UPDATER_LOG(WARNING, PSTR("Files could not be moved to the temporary LittleFS\n"));
            }
            changed = writePartitionTableWithSpiffsAtApp1AndNew(parts, count);
        }
    } else if(hasLargeEnoughAppPartitions(parts, count)) {
        UPDATER_LOG(DEBUG, PSTR("Partition is large enough, no change\n"));
        return false;
    } else {
        UPDATER_LOG(WARNING, PSTR("App partitions are smaller than %lu bytes\n"), (uint32_t) AMS_PARTITION_APP_SIZE);
        logPartitionTable(parts, count);
        if(!canMigratePartitionTable(parts, count)) {
            UPDATER_LOG(WARNING, PSTR("Not able to migrate partition table\n"));
            return false;
        }
        if(!allocateBuffer()) return false;
        if(active->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_MIN) {
            // Before we repartition, we need to make sure the firmware is running from the first app partition
            return relocateAppToFirst(active, parts, count);
        }
        UPDATER_LOG(INFO, PSTR("Small partition, repartitioning\n"));
        changed = hasFiles() ? writePartitionTableWithSpiffsAtOldAndApp1(parts, count) : writePartitionTableFinal(parts, count);
    }

    if(!changed) {
        // A failed write can leave a damaged table behind, and the device will not boot with that
        esp_partition_info_t current[AMS_PARTITION_MAX_ENTRIES];
        uint8_t currentCount = readPartitionTable(current, AMS_PARTITION_MAX_ENTRIES);
        if(currentCount != count || memcmp(current, parts, count * sizeof(esp_partition_info_t)) != 0) {
            UPDATER_LOG(ERROR, PSTR("Partition table was damaged, writing the original back\n"));
            if(!writePartitionTable(parts, count)) {
                UPDATER_LOG(ERROR, PSTR("Unable to restore the partition table\n"));
            }
        }
    }
    return changed;
}

bool AmsFirmwareUpdater::relocateAppToFirst(const esp_partition_t* active, const esp_partition_info_t* parts, uint8_t count) {
    const esp_partition_t* app0 = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_MIN, NULL);
    if(app0 == NULL) {
        UPDATER_LOG(ERROR, PSTR("No first app partition\n"));
        return false;
    }

    UPDATER_LOG(INFO, PSTR("Relocating %s to %s\n"), active->label, app0->label);

    esp_partition_info_t p_active, p_app0;
    if(!findPartition(active->label, parts, count, &p_active)) {
        UPDATER_LOG(ERROR, PSTR("Unable to find partition info for active partition\n"));
        return false;
    }
    if(!findPartition(app0->label, parts, count, &p_app0)) {
        UPDATER_LOG(ERROR, PSTR("Unable to find partition info for first app partition\n"));
        return false;
    }

    if(!copyData(&p_active, &p_app0)) {
        UPDATER_LOG(ERROR, PSTR("Unable to copy %s to %s\n"), active->label, app0->label);
        return false;
    }

    // Also validates the copied image
    if(esp_ota_set_boot_partition(app0) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to set %s active\n"), app0->label);
        return false;
    }
    return true;
}

uint8_t AmsFirmwareUpdater::readPartitionTable(esp_partition_info_t* parts, uint8_t max) {
    uint8_t count = 0;
    for(uint8_t i = 0; i < max; i++) {
        if(esp_flash_read(NULL, &parts[i], AMS_PARTITION_TABLE_OFFSET + i * sizeof(esp_partition_info_t), sizeof(esp_partition_info_t)) != ESP_OK) {
            UPDATER_LOG(ERROR, PSTR("Unable to read partition %d\n"), i);
            return 0;
        }
        if(parts[i].magic != ESP_PARTITION_MAGIC) {
            break;
        }
        count++;
    }
    return count;
}

void AmsFirmwareUpdater::logPartitionTable(const esp_partition_info_t* parts, uint8_t count) {
    for(uint8_t i = 0; i < count; i++) {
        UPDATER_LOG(INFO, PSTR("Partition %d: %-8.16s type %d:%02X, offset 0x%06X, size 0x%06X\n"), i, (const char*) parts[i].label, parts[i].type, parts[i].subtype, parts[i].pos.offset, parts[i].pos.size);
    }
}

bool AmsFirmwareUpdater::findPartition(const char* label, const esp_partition_info_t* parts, uint8_t count, esp_partition_info_t* info) {
    for(uint8_t i = 0; i < count; i++) {
        if(strncmp((const char*) parts[i].label, label, sizeof(parts[i].label)) == 0) {
            memcpy(info, &parts[i], sizeof(esp_partition_info_t));
            return true;
        }
    }
    return false;
}

bool AmsFirmwareUpdater::hasLargeEnoughAppPartitions(const esp_partition_info_t* parts, uint8_t count) {
    if(count < 4) return false;
    const esp_partition_info_t& app0 = parts[2];
    const esp_partition_info_t& app1 = parts[3];
    return app0.type == ESP_PARTITION_TYPE_APP && app0.subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 && app0.pos.size >= AMS_PARTITION_APP_SIZE
        && app1.type == ESP_PARTITION_TYPE_APP && app1.subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1 && app1.pos.size >= AMS_PARTITION_APP_SIZE;
}

bool AmsFirmwareUpdater::canMigratePartitionTable(const esp_partition_info_t* parts, uint8_t count) {
    // The layout of the Arduino default partition table. Old releases had no coredump partition.
    const uint8_t expected[6][2] = {
        { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS },
        { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA },
        { ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0 },
        { ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1 },
        { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS },
        { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP },
    };
    if(count < 5) {
        UPDATER_LOG(WARNING, PSTR("Cannot migrate: %d partitions, expected 5 or 6\n"), count);
        return false;
    }
    uint8_t checked = count == 5 ? 5 : 6;
    for(uint8_t i = 0; i < checked; i++) {
        if(parts[i].type != expected[i][0] || parts[i].subtype != expected[i][1]) {
            UPDATER_LOG(WARNING, PSTR("Cannot migrate: partition %d is type %d:%02X, expected %d:%02X\n"), i, parts[i].type, parts[i].subtype, expected[i][0], expected[i][1]);
            return false;
        }
    }
    // The new app partitions and LittleFS are laid out from the end of otadata to the start of coredump
    for(uint8_t i = 1; i < checked - 1; i++) {
        if(parts[i].pos.offset + parts[i].pos.size != parts[i+1].pos.offset) {
            UPDATER_LOG(WARNING, PSTR("Cannot migrate: partition %d does not start where partition %d ends\n"), i+1, i);
            return false;
        }
    }
    esp_partition_info_t coredump;
    if(!getCoredumpPartition(parts, count, &coredump)) {
        return false;
    }
    uint32_t available = coredump.pos.offset - parts[2].pos.offset;
    uint32_t needed = (AMS_PARTITION_APP_SIZE * 2) + AMS_PARTITION_MIN_SPIFFS_SIZE;
    if(available < needed) {
        UPDATER_LOG(WARNING, PSTR("Cannot migrate: %lu bytes for apps and LittleFS, need %lu\n"), available, needed);
        return false;
    }
    return true;
}

/*
 * The coredump partition of the table, or, for tables without one, a new one at the end of the last
 * partition. That is the end of the old LittleFS, so it may only be written once the files are moved.
 */
bool AmsFirmwareUpdater::getCoredumpPartition(const esp_partition_info_t* parts, uint8_t count, esp_partition_info_t* coredump) {
    if(count == 0) return false;
    for(uint8_t i = 0; i < count; i++) {
        if(parts[i].type == ESP_PARTITION_TYPE_DATA && parts[i].subtype == ESP_PARTITION_SUBTYPE_DATA_COREDUMP) {
            memcpy(coredump, &parts[i], sizeof(esp_partition_info_t));
            return true;
        }
    }
    const esp_partition_info_t& last = parts[count - 1];
    uint32_t end = last.pos.offset + last.pos.size;
    if(last.type != ESP_PARTITION_TYPE_DATA || last.subtype != ESP_PARTITION_SUBTYPE_DATA_SPIFFS || last.pos.size < AMS_PARTITION_COREDUMP_SIZE) {
        UPDATER_LOG(WARNING, PSTR("No coredump partition, and no LittleFS at the end to make room for one\n"));
        return false;
    }
    memset(coredump, 0, sizeof(esp_partition_info_t));
    coredump->magic = ESP_PARTITION_MAGIC;
    coredump->type = ESP_PARTITION_TYPE_DATA;
    coredump->subtype = ESP_PARTITION_SUBTYPE_DATA_COREDUMP;
    coredump->pos.offset = end - AMS_PARTITION_COREDUMP_SIZE;
    coredump->pos.size = AMS_PARTITION_COREDUMP_SIZE;
    memcpy(coredump->label, "coredump", 8);
    return true;
}

bool AmsFirmwareUpdater::hasCoredumpPartition(const esp_partition_info_t* parts, uint8_t count) {
    for(uint8_t i = 0; i < count; i++) {
        if(parts[i].type == ESP_PARTITION_TYPE_DATA && parts[i].subtype == ESP_PARTITION_SUBTYPE_DATA_COREDUMP) {
            return true;
        }
    }
    return false;
}

bool AmsFirmwareUpdater::hasTwoSpiffs(const esp_partition_info_t* parts, uint8_t count) {
    uint8_t spiffs = 0;
    for(uint8_t i = 0; i < count; i++) {
        if(parts[i].type == ESP_PARTITION_TYPE_DATA && parts[i].subtype == ESP_PARTITION_SUBTYPE_DATA_SPIFFS) {
            spiffs++;
        }
    }
    return spiffs == 2;
}

bool AmsFirmwareUpdater::spiffsOnCorrectLocation(const esp_partition_info_t* parts, uint8_t count) {
    if(count < 3) return false;
    uint32_t expectedOffset = parts[2].pos.offset + AMS_PARTITION_APP_SIZE + AMS_PARTITION_APP_SIZE;
    for(uint8_t i = 0; i < count; i++) {
        if(parts[i].type == ESP_PARTITION_TYPE_DATA && parts[i].subtype == ESP_PARTITION_SUBTYPE_DATA_SPIFFS && parts[i].pos.offset == expectedOffset) {
            return true;
        }
    }
    return false;
}

bool AmsFirmwareUpdater::isPartitionTableSane(const esp_partition_info_t* parts, uint8_t count) {
    const esp_partition_t* running = esp_ota_get_running_partition();
    uint32_t flashSize = ESP.getFlashChipSize();
    uint32_t previousEnd = AMS_PARTITION_TABLE_OFFSET + ESP_PARTITION_TABLE_MAX_LEN;
    bool keepsRunningApp = false;
    for(uint8_t i = 0; i < count; i++) {
        const esp_partition_info_t& p = parts[i];
        if(p.magic != ESP_PARTITION_MAGIC || p.pos.size == 0 || p.pos.offset < previousEnd || p.pos.offset + p.pos.size > flashSize
            || (p.type == ESP_PARTITION_TYPE_APP && p.pos.offset % 0x10000 != 0)) {
            UPDATER_LOG(ERROR, PSTR("Refusing to write partition table: partition %d (%.16s) at 0x%06X with size 0x%06X is invalid\n"), i, (const char*) p.label, p.pos.offset, p.pos.size);
            return false;
        }
        if(running != NULL && p.type == ESP_PARTITION_TYPE_APP && p.subtype == running->subtype && p.pos.offset == running->address && p.pos.size >= running->size) {
            keepsRunningApp = true;
        }
        previousEnd = p.pos.offset + p.pos.size;
    }
    if(!keepsRunningApp) {
        UPDATER_LOG(ERROR, PSTR("Refusing to write partition table without the running app partition\n"));
        return false;
    }
    return true;
}

bool AmsFirmwareUpdater::writePartitionTable(const esp_partition_info_t* parts, uint8_t count) {
    size_t length = count * sizeof(esp_partition_info_t);
    if(count == 0 || length + sizeof(esp_partition_info_t) > ESP_PARTITION_TABLE_MAX_LEN || buf == NULL) {
        return false;
    }
    if(!isPartitionTableSane(parts, count)) {
        return false;
    }
    UPDATER_LOG(INFO, PSTR("Writing partition table\n"));
    logPartitionTable(parts, count);

    // The whole table and its MD5 entry are prepared in RAM, so the table sector is erased and written in one go
    memset(buf, 0xFF, UPDATE_BUF_SIZE);
    memcpy(buf, parts, length);
    MD5Builder md5;
    md5.begin();
    md5.add(buf, length);
    md5.calculate();
    uint16_t md5Magic = ESP_PARTITION_MAGIC_MD5;
    memcpy(buf + length, &md5Magic, sizeof(md5Magic));
    md5.getBytes(buf + length + ESP_PARTITION_MD5_OFFSET);
    size_t tableLength = length + sizeof(esp_partition_info_t);

    for(uint8_t attempt = 1; attempt <= 3; attempt++) {
        esp_err_t err = esp_flash_erase_region(NULL, AMS_PARTITION_TABLE_OFFSET, UPDATE_BUF_SIZE);
        if(err == ESP_OK) {
            err = esp_flash_write(NULL, buf, AMS_PARTITION_TABLE_OFFSET, tableLength);
        }
        if(err == ESP_OK) {
            bool verified = true;
            uint8_t readBack[sizeof(esp_partition_info_t)];
            for(size_t pos = 0; pos < tableLength && verified; pos += sizeof(readBack)) {
                verified = esp_flash_read(NULL, readBack, AMS_PARTITION_TABLE_OFFSET + pos, sizeof(readBack)) == ESP_OK
                    && memcmp(readBack, buf + pos, sizeof(readBack)) == 0;
            }
            if(verified) {
                return true;
            }
            UPDATER_LOG(ERROR, PSTR("Partition table did not verify after writing (attempt %d)\n"), attempt);
        } else {
            UPDATER_LOG(ERROR, PSTR("Unable to write partition table: %s (attempt %d)\n"), esp_err_to_name(err), attempt);
        }
    }
    return false;
}

bool AmsFirmwareUpdater::copyData(const esp_partition_info_t* src, esp_partition_info_t* dst, bool eraseFirst) {
    if(eraseFirst && esp_flash_erase_region(NULL, dst->pos.offset, dst->pos.size) != ESP_OK) {
        return false;
    }
    uint32_t pos = 0;
    while(pos < min(src->pos.size, dst->pos.size)) {
        if(esp_flash_read(NULL, buf, src->pos.offset + pos, UPDATE_BUF_SIZE) != ESP_OK) {
            return false;
        }
        if(esp_flash_write(NULL, buf, dst->pos.offset + pos, UPDATE_BUF_SIZE) != ESP_OK) {
            return false;
        }
        pos += UPDATE_BUF_SIZE;
    }
    return true;
}

bool AmsFirmwareUpdater::copyFile(fs::LittleFSFS* srcFs, fs::LittleFSFS* dstFs, const char* filename) {
    if(srcFs->exists(filename)) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::INFO))
        #endif
        debugger->printf_P(PSTR("Copying file %s\n"), filename);
        File src = srcFs->open(filename, "r");
        File dst = dstFs->open(filename, "w");

        size_t size;
        while((size = src.readBytes((char*) buf, UPDATE_BUF_SIZE)) > 0) {
            dst.write((uint8_t*) buf, size);
        }
        dst.flush();
        dst.close();
        src.close();
        return true;
    }
    return false;
}

bool AmsFirmwareUpdater::verifyChecksum() {
    const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
    if (!partition) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Partition for update not found\n"));
        return false;
    }

    MD5Builder md5;
    md5.begin();
    uint32_t offset = 0;
    uint32_t lengthLeft = updateStatus.size;
    while( lengthLeft > 0) {
        size_t bytes = (lengthLeft < UPDATE_BUF_SIZE) ? lengthLeft : UPDATE_BUF_SIZE;
        if(esp_partition_read(partition, offset, buf, bytes) != ESP_OK) {
            setError(AMS_UPDATE_ERR_READ);
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::ERROR))
            #endif
            debugger->printf_P(PSTR("Unable to read for MD5, offset %lu, bytes %lu\n"), offset, bytes);
            return false;
        }
        md5.add((uint8_t*) buf, bytes);
        lengthLeft -= bytes;
        offset += bytes;

        delay(1);
    }
    md5.calculate();

    if(md5.toString().equals(this->md5)) {
        return true;
    } else {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("MD5 %s does not match expected %s\n"), md5.toString().c_str(), this->md5.c_str());
        return false;
    }
}

bool AmsFirmwareUpdater::hasFiles() {
    if(!LittleFS.begin()) return false;
    if(LittleFS.exists(FILE_MQTT_CA)) return true;
    if(LittleFS.exists(FILE_MQTT_CERT)) return true;
    if(LittleFS.exists(FILE_MQTT_KEY)) return true;
    if(LittleFS.exists(FILE_DAYPLOT)) return true;
    if(LittleFS.exists(FILE_MONTHPLOT)) return true;
    if(LittleFS.exists(FILE_ENERGYACCOUNTING)) return true;
    if(LittleFS.exists(FILE_PRICE_CONF)) return true;
    return false;
}

bool AmsFirmwareUpdater::writePartitionTableWithSpiffsAtOldAndApp1(const esp_partition_info_t* parts, uint8_t count) {
    UPDATER_LOG(INFO, PSTR("Writing partition table with LittleFS at old location and app1\n"));
    // nvs, otadata, app0, app1, spiffs and, if the table has one, coredump. The old LittleFS keeps its size.
    uint8_t entries = hasCoredumpPartition(parts, count) ? 6 : 5;
    if(count < entries) return false;

    esp_partition_info_t table[6];
    memcpy(table, parts, entries * sizeof(esp_partition_info_t));
    esp_partition_info_t& p_app1 = table[3];
    esp_partition_info_t& p_spiffs = table[4];

    memset(p_app1.label, 0, sizeof(p_app1.label));
    memcpy(p_app1.label, "tmpfs", 5);
    p_app1.type = ESP_PARTITION_TYPE_DATA;
    p_app1.subtype = ESP_PARTITION_SUBTYPE_DATA_SPIFFS;

    memset(p_spiffs.label, 0, sizeof(p_spiffs.label));
    memcpy(p_spiffs.label, "oldfs", 5);

    if(!writePartitionTable(table, entries)) return false;

    // Clearing app1 partition
    if(esp_flash_erase_region(NULL, p_app1.pos.offset, p_app1.pos.size) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to erase app1\n"));
    }

    return true;
}

bool AmsFirmwareUpdater::writePartitionTableWithSpiffsAtApp1AndNew(const esp_partition_info_t* parts, uint8_t count) {
    UPDATER_LOG(INFO, PSTR("Writing partition table with LittleFS at app1 and new location\n"));
    if(count < 5) return false;

    // parts holds nvs, otadata, app0, tmpfs (old app1), oldfs and, if the table has one, coredump.
    // The files are copied out of oldfs by now, so a missing coredump can be placed at its end.
    bool newCoredump = !hasCoredumpPartition(parts, count);
    esp_partition_info_t table[7];
    memset(table, 0, sizeof(table));
    memcpy(&table[0], &parts[0], 4 * sizeof(esp_partition_info_t));
    memcpy(&table[5], &parts[4], sizeof(esp_partition_info_t));
    if(!getCoredumpPartition(parts, count, &table[6])) return false;
    const esp_partition_info_t& p_app0 = table[2];
    const esp_partition_info_t& p_app1 = table[3];
    esp_partition_info_t& p_dummy = table[4];
    esp_partition_info_t& p_spiffs = table[5];
    const esp_partition_info_t& p_coredump = table[6];

    memset(p_spiffs.label, 0, sizeof(p_spiffs.label));
    memcpy(p_spiffs.label, "newfs", 5);
    p_spiffs.pos.offset = p_app0.pos.offset + AMS_PARTITION_APP_SIZE + AMS_PARTITION_APP_SIZE;
    p_spiffs.pos.size = p_coredump.pos.offset - p_spiffs.pos.offset;

    p_dummy.magic = ESP_PARTITION_MAGIC;
    p_dummy.type = ESP_PARTITION_TYPE_DATA;
    p_dummy.subtype = ESP_PARTITION_SUBTYPE_DATA_FAT;
    p_dummy.pos.offset = p_app1.pos.offset + p_app1.pos.size;
    p_dummy.pos.size = p_spiffs.pos.offset - p_dummy.pos.offset;
    p_dummy.flags = p_app0.flags;
    memcpy(p_dummy.label, "dummy", 5);

    if(!writePartitionTable(table, 7)) return false;

    // Clearing dummy partition
    if(esp_flash_erase_region(NULL, p_dummy.pos.offset, p_dummy.pos.size) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to erase dummy partition\n"));
    }

    // Clearing spiffs partition
    if(esp_flash_erase_region(NULL, p_spiffs.pos.offset, p_spiffs.pos.size) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to erase spiffs partition\n"));
    }

    // A new coredump partition still holds the end of the old LittleFS
    if(newCoredump && esp_flash_erase_region(NULL, p_coredump.pos.offset, p_coredump.pos.size) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to erase coredump partition\n"));
    }

    return true;
}

bool AmsFirmwareUpdater::writePartitionTableFinal(const esp_partition_info_t* parts, uint8_t count) {
    if(count < 5) return false;
    esp_partition_info_t p_nvs = parts[0], p_ota = parts[1], p_app0 = parts[2], p_app1 = parts[3], p_spiffs = parts[4], p_coredump;
    if(p_spiffs.subtype != ESP_PARTITION_SUBTYPE_DATA_SPIFFS) {
        // Migrating with files: index 4 is the dummy partition
        if(count < 7) return false;
        p_spiffs = parts[5];
    }
    // Without files to keep, a table without coredump gets one at the end of the old LittleFS
    bool newCoredump = !hasCoredumpPartition(parts, count);
    if(!getCoredumpPartition(parts, count, &p_coredump)) return false;

    p_app0.magic = ESP_PARTITION_MAGIC;
    p_app0.type = ESP_PARTITION_TYPE_APP;
    p_app0.subtype = ESP_PARTITION_SUBTYPE_APP_OTA_0;
    p_app0.pos.offset = p_ota.pos.offset + p_ota.pos.size;
    p_app0.pos.size = AMS_PARTITION_APP_SIZE;

    p_app1.magic = ESP_PARTITION_MAGIC;
    p_app1.type = ESP_PARTITION_TYPE_APP;
    p_app1.subtype = ESP_PARTITION_SUBTYPE_APP_OTA_1;
    p_app1.pos.offset = p_app0.pos.offset + p_app0.pos.size;
    p_app1.pos.size = AMS_PARTITION_APP_SIZE;
    p_app1.flags = p_app0.flags;

    p_spiffs.magic = ESP_PARTITION_MAGIC;
    p_spiffs.type = ESP_PARTITION_TYPE_DATA;
    p_spiffs.subtype = ESP_PARTITION_SUBTYPE_DATA_SPIFFS;
    p_spiffs.pos.offset = p_app1.pos.offset + p_app1.pos.size;
    p_spiffs.pos.size = p_coredump.pos.offset - p_spiffs.pos.offset;
    p_spiffs.flags = p_app0.flags;

    memset(p_app0.label, 0, 16);
    memset(p_app1.label, 0, 16);
    memset(p_spiffs.label, 0, 16);

    memcpy(p_app0.label, "app0", 4);
    memcpy(p_app1.label, "app1", 4);
    memcpy(p_spiffs.label, "spiffs", 6);

    esp_partition_info_t table[6] = { p_nvs, p_ota, p_app0, p_app1, p_spiffs, p_coredump };
    if(!writePartitionTable(table, 6)) return false;

    // Clearing app1 partition
    if(esp_flash_erase_region(NULL, p_app1.pos.offset, p_app1.pos.size) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to erase app1 partition\n"));
    }

    if(newCoredump && esp_flash_erase_region(NULL, p_coredump.pos.offset, p_coredump.pos.size) != ESP_OK) {
        UPDATER_LOG(ERROR, PSTR("Unable to erase coredump partition\n"));
    }

    // Recreating image header on app1, just by copying from app0
    esp_image_header_t h_app0;
    if(esp_flash_read(NULL, buf, p_app0.pos.offset, sizeof(&h_app0)) == ESP_OK) {
        if(esp_flash_write(NULL, buf, p_app1.pos.offset, sizeof(&h_app0)) != ESP_OK) {
            UPDATER_LOG(ERROR, PSTR("Unable to write header to app1\n"));
        }
    } else {
        UPDATER_LOG(ERROR, PSTR("Unable to read header from app0\n"));
    }

    return true;
}

bool AmsFirmwareUpdater::moveLittleFsFromOldToApp1() {
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("Moving LittleFS from old to temporary\n"));

    fs::LittleFSFS oldFs, tmpFs;
    if(oldFs.begin(false, "/oldfs", 10, "oldfs")) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Successfully found LittleFS at old location\n"));
    } else {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Unable to start existing filesystem\n"));
        return false;
    }

    if(tmpFs.begin(true, "/tmpfs", 10, "tmpfs")) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Successfully created LittleFS at temporary location\n"));
    } else {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Unable to start temporary filesystem\n"));
        return false;
    }
    copyFile(&oldFs, &tmpFs, FILE_MQTT_CA);
    copyFile(&oldFs, &tmpFs, FILE_MQTT_CERT);
    copyFile(&oldFs, &tmpFs, FILE_MQTT_KEY);
    copyFile(&oldFs, &tmpFs, FILE_DAYPLOT);
    copyFile(&oldFs, &tmpFs, FILE_MONTHPLOT);
    copyFile(&oldFs, &tmpFs, FILE_ENERGYACCOUNTING);
    copyFile(&oldFs, &tmpFs, FILE_PRICE_CONF);
    return true;
}

bool AmsFirmwareUpdater::moveLittleFsFromApp1ToNew() {
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("Moving LittleFS from temporary to new\n"));

    fs::LittleFSFS newFs, tmpFs;
    if(tmpFs.begin(false, "/tmpfs", 10, "tmpfs")) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Successfully found LittleFS at temporary location\n"));
    } else {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Unable to start temporary filesystem\n"));
        return false;
    }
    if(newFs.begin(true, "/newfs", 10, "newfs")) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Successfully created LittleFS at new location\n"));
    } else {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("Unable to start new filesystem\n"));
        return false;
    }
    copyFile(&tmpFs, &newFs, FILE_MQTT_CA);
    copyFile(&tmpFs, &newFs, FILE_MQTT_CERT);
    copyFile(&tmpFs, &newFs, FILE_MQTT_KEY);
    copyFile(&tmpFs, &newFs, FILE_DAYPLOT);
    copyFile(&tmpFs, &newFs, FILE_MONTHPLOT);
    copyFile(&tmpFs, &newFs, FILE_ENERGYACCOUNTING);
    copyFile(&tmpFs, &newFs, FILE_PRICE_CONF);
    return true;
}
#elif defined(ESP8266)
uintptr_t AmsFirmwareUpdater::getFirmwareUpdateStart() {
    return AMS_FLASH_OTA_START;
}

uint32_t AmsFirmwareUpdater::getMaxFirmwareSize() {
    uint32_t start = getFirmwareUpdateStart();
    if(FS_PHYS_ADDR <= start) return 0;
    return min((uint32_t) AMS_FLASH_MAX_SKETCH_SIZE, (uint32_t) (FS_PHYS_ADDR - start));
}

bool AmsFirmwareUpdater::isFlashReadyForNextUpdateVersion(uint32_t size) {
    UPDATER_LOG(INFO, PSTR("Checking if we can upgrade\n"));

    uint32_t max = getMaxFirmwareSize();
    if(max == 0) {
        UPDATER_LOG(ERROR, PSTR("No room for OTA update\n"));
        return false;
    }

    if(!ESP.checkFlashConfig(false)) {
        UPDATER_LOG(ERROR, PSTR("checkFlashConfig failed\n"));
        return false;
    }

    if(size > max) {
        UPDATER_LOG(ERROR, PSTR("Firmware of %lu bytes does not fit, room for %lu\n"), size, max);
        return false;
    }
    UPDATER_LOG(INFO, PSTR("Ready for next update version\n"));
    return true;
}

bool AmsFirmwareUpdater::writeBufferToFlash() {
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("Writing buffer to flash\n"));
    yield();
    uint32_t offset = updateStatus.block_position * UPDATE_BUF_SIZE;
    if(offset + UPDATE_BUF_SIZE > getMaxFirmwareSize()) {
        UPDATER_LOG(ERROR, PSTR("Firmware does not fit, room for %lu bytes\n"), getMaxFirmwareSize());
        setError(AMS_UPDATE_ERR_TOO_LARGE);
        return false;
    }
    uintptr_t currentAddress = getFirmwareUpdateStart() + offset;
    uint32_t sector = currentAddress/FLASH_SECTOR_SIZE;

    if (currentAddress % FLASH_SECTOR_SIZE == 0) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::DEBUG))
        #endif
        debugger->printf_P(PSTR("flashEraseSector(%lu)\n"), sector);
        yield();
        if(!ESP.flashEraseSector(sector)) {
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::ERROR))
            #endif
            debugger->printf_P(PSTR("flashEraseSector(%lu) failed\n"), sector);
            setError(AMS_UPDATE_ERR_ERASE);
            return false;
        }
    }

    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::DEBUG))
    #endif
    debugger->printf_P(PSTR("flashWrite(%lu)\n"), sector);
    yield();
    if(!ESP.flashWrite(currentAddress, buf, UPDATE_BUF_SIZE)) {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("flashWrite(%lu, buf, %lu) failed\n"), currentAddress, UPDATE_BUF_SIZE);
        setError(AMS_UPDATE_ERR_WRITE);
        return false;
    }
    updateStatus.block_position++;
    return true;
}

bool AmsFirmwareUpdater::verifyChecksum() {
    MD5Builder md5;
    md5.begin();
    uint32_t offset = 0;
    uint32_t lengthLeft = updateStatus.size;
    while( lengthLeft > 0) {
        size_t bytes = (lengthLeft < UPDATE_BUF_SIZE) ? lengthLeft : UPDATE_BUF_SIZE;
        uintptr_t currentAddress = getFirmwareUpdateStart() + offset;
        if(!ESP.flashRead(currentAddress, buf, bytes)) {
            setError(AMS_UPDATE_ERR_READ);
            #if defined(AMS_REMOTE_DEBUG)
            if (debugger->isActive(RemoteDebug::ERROR))
            #endif
            debugger->printf_P(PSTR("Unable to read for MD5, offset %lu, bytes %lu\n"), offset, bytes);
            return false;
        }
        md5.add((uint8_t*) buf, bytes);
        lengthLeft -= bytes;
        offset += bytes;

        delay(1);
    }
    md5.calculate();

    if(md5.toString().equals(this->md5)) {
        return true;
    } else {
        #if defined(AMS_REMOTE_DEBUG)
        if (debugger->isActive(RemoteDebug::ERROR))
        #endif
        debugger->printf_P(PSTR("MD5 %s does not match expected %s\n"), md5.toString().c_str(), this->md5.c_str());
        return false;
    }
}

bool AmsFirmwareUpdater::activateNewFirmware() {
    #if defined(AMS_REMOTE_DEBUG)
    if (debugger->isActive(RemoteDebug::INFO))
    #endif
    debugger->printf_P(PSTR("Activating new firmware, start at %lu, size is %lu\n"), getFirmwareUpdateStart(), updateStatus.size);

    eboot_command ebcmd;
    ebcmd.action = ACTION_COPY_RAW;
    ebcmd.args[0] = getFirmwareUpdateStart();
    ebcmd.args[1] = 0x00000;
    ebcmd.args[2] = updateStatus.size;
    eboot_command_write(&ebcmd);
    return true;
}
#endif

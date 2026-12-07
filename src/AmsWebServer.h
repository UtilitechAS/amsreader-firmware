/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 * 
 */

#ifndef _AMSWEBSERVER_h
#define _AMSWEBSERVER_h

#include "Arduino.h"
#include "AmsMqttHandler.h"
#include "AmsConfiguration.h"
#include "HwTools.h"
#include "AmsData.h"
#include "AmsStorage.h"
#include "AmsDataStorage.h"
#include "AmsFirmwareUpdater.h"
#include "EnergyAccounting.h"
#include "Uptime.h"
#if defined(AMS_REMOTE_DEBUG)
#include "RemoteDebug.h"
#endif
#include "PriceService.h"
#include "RealtimePlot.h"
#include "ConnectionHandler.h"
#include "AmsJsonGenerator.h"

#if defined(ESP8266)
	#include <ESP8266WiFi.h>
	#include <ESP8266WebServer.h>
	#include <ESP8266HTTPClient.h>
	#include <ESP8266httpUpdate.h>
	#include <ESP8266SSDP.h>
#elif defined(ESP32) // ARDUINO_ARCH_ESP32
	#include <WiFi.h>
	#include <WebServer.h>
	#include <HTTPClient.h>
	#include <ESP32SSDP.h>
#else
	#warning "Unsupported board type"
#endif

#if defined(AMS_CLOUD)
#include "CloudConnector.h"
#endif
#if defined(ZMART_CHARGE)
#include "ZmartChargeCloudConnector.h"
#endif

#include "LittleFS.h"

#define WIFI_TEST_TIMEOUT 30000

#define FIRMWARE_UPLOAD_NONE 0
#define FIRMWARE_UPLOAD_RUNNING 1
#define FIRMWARE_UPLOAD_DONE 2
#define FIRMWARE_UPLOAD_FAILED 3
// Upload errors that do not come from the updater use negative codes, the updater's are positive
#define FIRMWARE_UPLOAD_ERR_EXTENSION -1

class AmsWebServer {
public:
	#if defined(AMS_REMOTE_DEBUG)
	AmsWebServer(uint8_t* buf, RemoteDebug* Debug, HwTools* hw, ResetDataContainer* rdc);
	#else
	AmsWebServer(uint8_t* buf, Stream* Debug, HwTools* hw, ResetDataContainer* rdc);
	#endif
    void setup(AmsConfiguration*, GpioConfig*, AmsData*, AmsDataStorage*, EnergyAccounting*, RealtimePlot*, AmsFirmwareUpdater*);
    void loop();
	#if defined(_CLOUDCONNECTOR_H)
	void setCloud(CloudConnector* cloud);
	#endif
	#if defined(ZMART_CHARGE)
	void setZmartCharge(ZmartChargeCloudConnector* zcloud);
	#endif
	void setTimezone(Timezone* tz);
	void setMqttEnabled(bool);
	void setPriceService(PriceService* ps);
	void setPriceSettings(String region, String currency);
	void setMeterConfig(uint8_t distributionSystem, uint16_t mainFuse, uint16_t productionCapacity);
	void setMqttHandler(AmsMqttHandler* mqttHandler);
	void setCustomMqttHandler(AmsMqttHandler* customMqttHandler);
	void setEnergySpeedometer(AmsMqttHandler* energySpeedometer);
	void setConnectionHandler(ConnectionHandler* ch);

private:
    #if defined(AMS_REMOTE_DEBUG)
    RemoteDebug* debugger;
    #else
    Stream* debugger;
    #endif
	ResetDataContainer* rdc;
	bool mqttEnabled = false;
	int maxPwr = 0;
	uint8_t distributionSystem = 0;
	uint16_t mainFuse = 0, productionCapacity = 0;

	HwTools* hw;
	Timezone* tz;
	PriceService* ps = NULL;
	AmsConfiguration* config;
	GpioConfig* gpioConfig;
	WebConfig webConfig;
	AmsData* meterState;
	AmsDataStorage* ds;
    EnergyAccounting* ea = NULL;
	RealtimePlot* rtp = NULL;
	AmsFirmwareUpdater* updater = NULL;
	AmsMqttHandler* mqttHandler = NULL;
	AmsMqttHandler* customMqttHandler = NULL;
	AmsMqttHandler* energySpeedometer = NULL;
	ConnectionHandler* ch = NULL;
	#if defined(_CLOUDCONNECTOR_H)
	CloudConnector* cloud = NULL;
	#endif
	#if defined(ZMART_CHARGE)
	ZmartChargeCloudConnector* zcloud = NULL;
	#endif
	bool uploading = false;
	File file;
	bool performRestart = false;
	uint8_t firmwareUploadState = 0;
	int8_t firmwareUploadError = 0;
	char priceRegion[17]  = {};
	char priceCurrency[4] = {};
	#if defined(AMS2MQTT_FIRMWARE_URL)
	char customFirmwareUrl[128] = AMS2MQTT_FIRMWARE_URL;
	#else
	char customFirmwareUrl[128] = {};
	#endif

	char* buf;

#if defined(ESP8266)
	ESP8266WebServer server;
#elif defined(ESP32)
	WebServer server;
#endif

	bool wifiTestInProgress = false;
	unsigned long wifiTestStarted = 0;
	uint8_t wifiTestStatusCode = 0;

	bool isAccessPointClient();
	bool checkSecurity(byte level, bool send401 = true);

	uint8_t computeServicesAggregate();
	ServiceStatusContext serviceStatusContext();

	void indexHtml();
	void indexJs();
	void indexCss();
	void faviconSvg();
	void logoSvg();

    void sysinfoJson();
    void dataJson();
	void dayplotJson();
	void monthplotJson();
	void energyPriceJson(); // Deprecated
	void importPriceJson();
	void exportPriceJson();
	void priceJson(uint8_t direction);
	void temperatureJson();
	void tariffJson();
	void realtimeJson();
	void priceConfigJson();
	void translationsJson();
	void cloudkeyJson();

	void wifiScan();
	void wifiTestStart();
	void wifiTestStatus();

	void configurationJson();
	void handleSave();
	void reboot();
	void upgrade();
	void firmwareHtml();
	void firmwarePost();
	void firmwareUpload();
	void firmwareUploadFailed(int8_t error);
	void isAliveCheck();
	void fwchannel();

	void mqttCaUpload();
	void mqttCaDelete();
	void mqttCertUpload();
	void mqttCertDelete();
	void mqttKeyUpload();
	void mqttKeyDelete();
	HTTPUpload& uploadFile(const char* path);
	void deleteFile(const char* path);

	void configFileDownload();
	void configFileUpload();
	void configFilePost();
	void factoryResetPost();

	void modifyDayPlot();
	void modifyMonthPlot();

	void notFound();
	void redirectToMain();
	void robotstxt();
	void ssdpSchema();

	void addConditionalCloudHeaders();
	void optionsGet();
};

#endif

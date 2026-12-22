/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source 5
 * 
 * @brief Program for ESP32 and ESP8266 to receive data from AMS electric meters and send to MQTT
 * 
 * @details This program was created to receive data from AMS electric meters via M-Bus, decode 
 * and send to a MQTT broker. The data packet structure supported by this software is specific 
 * to Norwegian meters, but may also support data from electricity providers in other countries. 
 */

#include <Arduino.h>
#include <math.h>

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ESP8266SSDP.h>
ADC_MODE(ADC_VCC);
#elif defined(ESP32)
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ESP32SSDP.h>
#include <esp_task_wdt.h>
#include "DnsGuard.h"
#if defined(BOARD_HAS_PSRAM)
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#endif
#endif
#if defined(AMS_CLOUD)
#include "CloudConnector.h"
#endif
#if defined(ZMART_CHARGE)
#include "ZmartChargeCloudConnector.h"
#endif

#define MAX_BOOT_CYCLES 8
#define WDT_TIMEOUT 120
#if defined(SLOW_PROC_TRIGGER_MS)
	#warning "Using predefined slow process trigger"
#else
	#define SLOW_PROC_TRIGGER_MS 1000
#endif

#define METER_SOURCE_NONE 0
#define METER_SOURCE_GPIO 1
#define METER_SOURCE_MQTT 2
#define METER_SOURCE_ESPNOW 3

#define METER_PARSER_PASSIVE 0
#define METER_PARSER_PULSE 2
#define METER_PARSER_KAMSTRUP 9

#define METER_ERROR_UNKNOWN_DATA 89
#define METER_ERROR_NO_DATA 90
#define METER_ERROR_BREAK 91
#define METER_ERROR_BUFFER 92
#define METER_ERROR_FIFO 93
#define METER_ERROR_FRAME 94
#define METER_ERROR_PARITY 95
#define METER_ERROR_RX 96
#define METER_ERROR_EXCEPTION 98
#define METER_ERROR_AUTODETECT 99

#include "LittleFS.h"

#include "FirmwareVersion.h"
#include "AmsStorage.h"
#include "AmsDataStorage.h"
#include "EnergyAccounting.h"
#include <MQTT.h>
#include <DNSServer.h>
#include <lwip/apps/sntp.h>

#include "hexutils.h"
#include "HwTools.h"

#include "ConnectionHandler.h"
#include "WiFiClientConnectionHandler.h"
#include "NetworkWatchdog.h"
#include "GatewayPing.h"
#include "WiFiAccessPointConnectionHandler.h"
#include "EthernetConnectionHandler.h"
#include "PriceService.h"
#include "RealtimePlot.h"
#include "AmsWebServer.h"
#include "AmsConfiguration.h"

#include "AmsMqttHandler.h"
#include "JsonMqttHandler.h"
#include "RawMqttHandler.h"
#include "DomoticzMqttHandler.h"
#include "HomeAssistantMqttHandler.h"
#include "PassthroughMqttHandler.h"

#include "CustomDefaults.h"

#include "MeterCommunicator.h"
#include "PassiveMeterCommunicator.h"
#if defined(AMS_KMP)
#include "KmpCommunicator.h"
#endif
#include "PulseMeterCommunicator.h"

#include "Uptime.h"
#include "NtpStatus.h"

#if defined(AMS_REMOTE_DEBUG)
#include "RemoteDebug.h"

#define debugV_P(x, ...)	if (Debug.isActive(Debug.VERBOSE)) 	{Debug.printf_P(x, ##__VA_ARGS__);Debug.println();}
#define debugD_P(x, ...)	if (Debug.isActive(Debug.DEBUG))	{Debug.printf_P(x, ##__VA_ARGS__);Debug.println();}
#define debugI_P(x, ...)	if (Debug.isActive(Debug.INFO)) 	{Debug.printf_P(x, ##__VA_ARGS__);Debug.println();}
#define debugW_P(x, ...)	if (Debug.isActive(Debug.WARNING)) 	{Debug.printf_P(x, ##__VA_ARGS__);Debug.println();}
#define debugE_P(x, ...)	if (Debug.isActive(Debug.ERROR)) 	{Debug.printf_P(x, ##__VA_ARGS__);Debug.println();}
#define debugA_P(x, ...)	if (Debug.isActive(Debug.ANY)) 		{Debug.printf_P(x, ##__VA_ARGS__);Debug.println();}
RemoteDebug Debug;
#else
#define debugV_P(x, ...)	{Serial.printf_P(x, ##__VA_ARGS__);Serial.println();}
#define debugD_P(x, ...)	{Serial.printf_P(x, ##__VA_ARGS__);Serial.println();}
#define debugI_P(x, ...)	{Serial.printf_P(x, ##__VA_ARGS__);Serial.println();}
#define debugW_P(x, ...)	{Serial.printf_P(x, ##__VA_ARGS__);Serial.println();}
#define debugE_P(x, ...)	{Serial.printf_P(x, ##__VA_ARGS__);Serial.println();}
#define debugA_P(x, ...)	{Serial.printf_P(x, ##__VA_ARGS__);Serial.println();}
HardwareSerial Debug = Serial;
#endif

#include "Timezones.h"

#include "AmsFirmwareUpdater.h"
#include "AmsJsonGenerator.h"

uint8_t commonBuffer[BUF_SIZE_COMMON];

HwTools hw;

DNSServer* dnsServer = NULL;

AmsConfiguration config;

PriceService* ps = NULL;

Timezone* tz = NULL;

ConnectionHandler* ch = NULL;

#if defined(ESP32)
__NOINIT_ATTR ResetDataContainer rdc;
#else
ResetDataContainer rdc;
#endif
AmsWebServer ws(commonBuffer, &Debug, &hw, &rdc);
NetworkWatchdog networkWatchdog(&rdc);
GatewayPing gatewayPing;

bool mqttEnabled = false;
AmsMqttHandler* mqttHandler = NULL;

#if defined(ESP32) && defined(ENERGY_SPEEDOMETER_PASS)
JsonMqttHandler* energySpeedometer = NULL;
MqttConfig energySpeedometerConfig = {
	"mqtt.sandtime.energy",
	8883,
	"",
	"amsleser",
	"",
	#if defined(ENERGY_SPEEDOMETER_USER)
	ENERGY_SPEEDOMETER_USER,
	#else
	"",
	#endif
	#if defined(ENERGY_SPEEDOMETER_PASS)
	ENERGY_SPEEDOMETER_PASS,
	#else
	"",
	#endif
	0,        // payloadFormat
	true,     // ssl
	0,        // magic
	false,    // stateUpdate
	0,        // stateUpdateInterval
	1000,     // timeout (ms)
	60,       // keepalive (s)
	0         // rebootMinutes
};
#endif

#if defined(CUSTOM_MQTT_HOST)
#ifndef CUSTOM_MQTT_PORT
#define CUSTOM_MQTT_PORT 1883
#endif
#ifndef CUSTOM_MQTT_USERNAME
#define CUSTOM_MQTT_USERNAME ""
#endif
#ifndef CUSTOM_MQTT_PASSWORD
#define CUSTOM_MQTT_PASSWORD ""
#endif
#ifndef CUSTOM_MQTT_PUBLISH_TOPIC
#define CUSTOM_MQTT_PUBLISH_TOPIC "ams"
#endif
#ifndef CUSTOM_MQTT_SUBSCRIBE_TOPIC
#define CUSTOM_MQTT_SUBSCRIBE_TOPIC ""
#endif
#ifndef CUSTOM_MQTT_PAYLOAD_FORMAT
#define CUSTOM_MQTT_PAYLOAD_FORMAT 0
#endif
#ifndef CUSTOM_MQTT_SSL
#define CUSTOM_MQTT_SSL false
#endif
#ifndef CUSTOM_MQTT_CA_VERIFY
#define CUSTOM_MQTT_CA_VERIFY false
#endif
#ifndef CUSTOM_MQTT_KEEPALIVE
#define CUSTOM_MQTT_KEEPALIVE 60
#endif
#ifndef CUSTOM_MQTT_TIMEOUT
#define CUSTOM_MQTT_TIMEOUT 1000
#endif
#ifndef CUSTOM_MQTT_STATE_UPDATE
#define CUSTOM_MQTT_STATE_UPDATE false
#endif
#ifndef CUSTOM_MQTT_STATE_UPDATE_INTERVAL
#define CUSTOM_MQTT_STATE_UPDATE_INTERVAL 10
#endif
AmsMqttHandler* customMqttHandler = NULL;
MqttConfig customMqttConfig = {
	CUSTOM_MQTT_HOST,
	CUSTOM_MQTT_PORT,
	"",  // clientId — filled at runtime from chip-derived unique name
	CUSTOM_MQTT_PUBLISH_TOPIC,
	CUSTOM_MQTT_SUBSCRIBE_TOPIC,
	CUSTOM_MQTT_USERNAME,
	CUSTOM_MQTT_PASSWORD,
	CUSTOM_MQTT_PAYLOAD_FORMAT,
	CUSTOM_MQTT_SSL,
	0,                                       // magic
	CUSTOM_MQTT_STATE_UPDATE,
	CUSTOM_MQTT_STATE_UPDATE_INTERVAL,
	CUSTOM_MQTT_TIMEOUT,
	CUSTOM_MQTT_KEEPALIVE,
	0                                        // rebootMinutes — managed by primary handler only
};
#endif

Stream *hanSerial;
HardwareSerial *hwSerial = NULL;
uint8_t rxBufferErrors = 0;

SystemConfig sysConfig;
GpioConfig gpioConfig;

MeterConfig meterConfig;
AmsData meterState;
bool ntpEnabled = false;

bool mdnsEnabled = false;

AmsFirmwareUpdater updater(&Debug, &hw, &meterState);

AmsDataStorage ds(&Debug);
#if defined(_CLOUDCONNECTOR_H)
CloudConnector *cloud = NULL;
#endif
#if defined(ZMART_CHARGE)
ZmartChargeCloudConnector *zcloud = NULL;
#endif

#if defined(ESP32)
__NOINIT_ATTR EnergyAccountingRealtimeData rtd;
RTC_DATA_ATTR uint8_t bootcount = 0;
#else
EnergyAccountingRealtimeData rtd;
uint32_t bootcount = 0;
#endif
EnergyAccounting ea(&Debug, &rtd);

RealtimePlot rtp;

MeterCommunicator* mc = NULL;
PassiveMeterCommunicator* passiveMc = NULL;
#if defined(AMS_KMP)
KmpCommunicator* kmpMc = NULL;
#endif
PulseMeterCommunicator* pulseMc = NULL;


bool networkConnected = false;
bool setupMode = false;

void configFileParse();
void connectToNetwork();
void toggleSetupMode();
void postConnect();
void MQTT_connect();
void handleDataSuccess(AmsData* data);
void handleTemperature(unsigned long now);
void handleSystem(unsigned long now);
void handleButton(unsigned long now);
void handlePriceService(unsigned long now);
void handleClear(unsigned long now);
void handleUiLanguage();
void handleEnergyAccounting();
void handleAnnouncements(unsigned long now);
void announceEvent(const char* event, const char* fields);
void announceHourSubstituted(time_t dataUpdateTime, bool estimated);
bool readHanPort();
void errorBlink();

void handleUpdater();
char ntpServerName[64] = "";
void handleNtp();
#if defined(ESP8266)
void handleMdns();
#endif
#if defined(ESP32) && defined(ENERGY_SPEEDOMETER_PASS)
void handleEnergySpeedometer();
#endif
#if defined(CUSTOM_MQTT_HOST)
void handleCustomMqtt();
#endif
#if defined(AMS_CLOUD)
void handleCloud();
#endif
unsigned long handleMqtt();
unsigned long handleWebserver();
void handleSmartConfig();
void handleMeterConfig();
void handleNetworkWatchdog();

uint8_t pulses = 0;
void onPulse();

bool checkVoltageIfNeeded(float range) {
	if(updater.getProgress() > 0) {
		return true; // Skip voltage check during firmware update
	}
	if(gpioConfig.powersaving != 3) {
		return true; // Skip voltage check if not in high power saving mode
	}
	return hw.isVoltageOptimal(range);
}

#if defined(ESP32)
void WiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
	if(setupMode) return; // None of this necessary in setup mode
	if(ch != NULL) ch->eventHandler(event, info);
	switch(event) {
		case ARDUINO_EVENT_ETH_GOT_IP:
		case ARDUINO_EVENT_WIFI_STA_GOT_IP:
		case ARDUINO_EVENT_ETH_GOT_IP6:
		case ARDUINO_EVENT_WIFI_STA_GOT_IP6: {
			dnsGuardEnforce(); // This is when the DNS table is written
			break;
		}
		case ARDUINO_EVENT_ETH_DISCONNECTED:
		case ARDUINO_EVENT_WIFI_STA_DISCONNECTED: {
			debugW_P(PSTR("Disconnected from network"));
			break;
		}
		case ARDUINO_EVENT_SC_FOUND_CHANNEL:
			debugI_P(PSTR("SmartConfig found channel"));
			break;
		case ARDUINO_EVENT_SC_GOT_SSID_PSWD:
			debugI_P(PSTR("SmartConfig got config"));
			break;
		default:
			debugD_P(PSTR("WiFi event: %s"), WiFi.eventName(event));
			break;
	}
}

void rxerr(int err) {
	if(passiveMc != NULL) {
		passiveMc->rxerr(err);
	}
}
#endif

uint8_t incrementBootCycleCounter(bool deepSleep) {
	#if defined(ESP8266)
		if(deepSleep) {
			if(ESP.rtcUserMemoryRead(0, &bootcount, sizeof(bootcount))) {
				bootcount++;
				ESP.rtcUserMemoryWrite(0, &bootcount, sizeof(bootcount));
			}
			return bootcount;
		} else {
			return ++bootcount;
		}
	#else
		return ++bootcount;
	#endif
}
void resetBootCycleCounter(bool deepSleep) {
	#if defined(ESP8266)
		bootcount = 0;
		if(deepSleep) {
			ESP.rtcUserMemoryWrite(0, &bootcount, sizeof(bootcount));
		}
	#else
		bootcount = 0;
	#endif
}

#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
// mbedTLS in Tasmota's libs is built with CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC=1,
// which forces every TLS allocation into internal SRAM and ignores PSRAM.
// Override the calloc/free hooks at runtime so the 16 KB SSL record buffers
// (and BIGNUM workspace during cert verify) land in PSRAM instead.
// Falls back to internal RAM if PSRAM is exhausted or absent.
static void *psaware_calloc(size_t n, size_t size) {
	void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	if(!p) p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	return p;
}
static void psaware_free(void *p) {
	heap_caps_free(p);
}
#endif

void setup() {
	Serial.begin(115200);

	#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
	if(ESP.getPsramSize() > 0) {
		mbedtls_platform_set_calloc_free(psaware_calloc, psaware_free);
	}
	#endif

	config.load(); // Need to run this to make sure all configuration have been migrated before we load GPIO config

	if(!config.getGpioConfig(gpioConfig)) {
		config.clearGpio(gpioConfig);
	}
	config.getSystemConfig(sysConfig);
	config.getMeterConfig(meterConfig);

	if(sysConfig.boardType < 20) {
		Serial.printf_P(PSTR("Applying default GPIO configuration for board type %d\n"), sysConfig.boardType);
		config.clearGpio(gpioConfig, false);
		hw.applyBoardConfig(sysConfig.boardType, gpioConfig, meterConfig, meterConfig.rxPin);
		config.setMeterConfig(meterConfig);
		config.setGpioConfig(gpioConfig);
	}

	delay(1);
	hw.setup(&sysConfig, &gpioConfig);
	hw.ledOff(LED_INTERNAL);
	hw.ledOff(LED_RED);
	hw.ledOff(LED_GREEN);
	hw.ledOff(LED_BLUE);

	if(gpioConfig.apPin != 0xFF) {
		pinMode(gpioConfig.apPin, INPUT_PULLUP);

		if(!hw.ledOn(LED_GREEN)) {
			hw.ledOn(LED_INTERNAL);
		}
		delay(1000);
		if(digitalRead(gpioConfig.apPin) == LOW) {
			if(!hw.ledOn(LED_RED)) {
				hw.ledFlashBlocking(LED_INTERNAL, 4);
			}
			delay(2000);
			if(digitalRead(gpioConfig.apPin) == LOW) {
				if(!hw.ledOff(LED_GREEN)) {
					hw.ledOn(LED_INTERNAL);
				}
				delay(2000);
				if(digitalRead(gpioConfig.apPin) == HIGH) {
					config.clear();
					if(!hw.ledFlashBlocking(LED_RED, 6)) {
						hw.ledFlashBlocking(LED_INTERNAL, 6);
					}
					rdc.cause = REBOOT_CAUSE_BTN_FACTORY_RESET;
					delay(250);
					ESP.restart();
					return;
				}
			}
		}
	}

	bool shared = false;
	if(meterConfig.rxPin == 3) {
		shared = true;
		Serial.flush();
		Serial.end();
		#if defined(ESP8266)
			SerialConfig serialConfig;
		#elif defined(ESP32)
			uint32_t serialConfig;
		#endif
		switch(meterConfig.parity) {
			case 2:
				serialConfig = SERIAL_7N1;
				break;
			case 3:
				serialConfig = SERIAL_8N1;
				break;
			case 7:
				serialConfig = SERIAL_8N2;
				break;
			case 10:
				serialConfig = SERIAL_7E1;
				break;
			default:
				serialConfig = SERIAL_8E1;
				break;
		}
		#if defined(ESP32)
			#if ARDUINO_USB_CDC_ON_BOOT
				Serial0.begin(meterConfig.baud == 0 ? 2400 : meterConfig.baud, serialConfig, -1, -1, meterConfig.invert);
			#else
				Serial.begin(meterConfig.baud == 0 ? 2400 : meterConfig.baud, serialConfig, -1, -1, meterConfig.invert);
			#endif
		#else
			Serial.begin(meterConfig.baud == 0 ? 2400 : meterConfig.baud, serialConfig, SERIAL_FULL, 1, meterConfig.invert);
		#endif
	}


	#if defined(AMS_REMOTE_DEBUG)
	Debug.setSerialEnabled(true);
	yield();
	#endif


	if(!hw.ledOn(LED_YELLOW)) {
		hw.ledOn(LED_INTERNAL);
	}
	debugI_P(PSTR("AMS reader %s started"), FirmwareVersion::VersionString);
	debugI_P(PSTR("Configuration version: %d, board type: %d"), config.getConfigVersion(), sysConfig.boardType);
	float vcc = hw.getVcc();
	debugI_P(PSTR("Voltage: %.2fV"), vcc);

	bool deepSleep = false; // Disable for now, as it makes it difficult to debug why devices rebooted
	#if defined(ESP32)
	float allowedDrift = bootcount * 0.01;
	#else
	float allowedDrift = gpioConfig.vccBootLimit == 0 ? 0.05 : 3.3 - min(3.29, gpioConfig.vccBootLimit / 10.0); // Make sure boot limit is never above 3.3v
	deepSleep = gpioConfig.vccBootLimit > 0; // If a boot limit is set, we are assume the hardware has been configured for deep sleep (Hint: GPIO16)
	#endif
	while(!hw.isVoltageOptimal(allowedDrift)) {
		uint8_t bootCycles = incrementBootCycleCounter(deepSleep);
		#if defined(ESP32)
			allowedDrift = bootCycles * 0.01;
		#endif
		debugW_P(PSTR("Voltage is outside optimal range (%.2fV)"), allowedDrift);
		if(gpioConfig.apPin != 0xFF && digitalRead(gpioConfig.apPin) == LOW) {
			debugW_P(PSTR("AP button is pressed, skipping voltage wait"));
			break;
		} else if(bootCycles < MAX_BOOT_CYCLES) {
			int secs = MAX_BOOT_CYCLES - bootCycles;
			if(deepSleep) {
				debugI_P(PSTR("Sleeping for %d seconds to allow capacitor charge (%d.cycle)"), secs, bootCycles);
				Serial.flush();
				ESP.deepSleep(secs * 1000000); // Deep sleep to allow output cap to charge up
				return;
			} else {
				debugI_P(PSTR("Waiting (no sleep) for %d seconds to allow capacitor charge (%d.cycle)"), secs, bootCycles);
				delay(secs * 1000); // Just delay to allow output cap to charge up
				vcc = hw.getVcc();
				debugI_P(PSTR("Voltage: %.2fV"), vcc);
			}
		} else {
			debugE_P(PSTR("Voltage not reaching optimal level after multiple attempts, continuing boot"));
			hw.setMaxVcc(vcc); // Since we had to sleep, set max Vcc to current level because this is probably the highest we will get
			break;
		}
	}
	#if defined(ESP8266)
	resetBootCycleCounter(deepSleep);
	#endif

	if(rdc.magic != 0x4b) { // Bump when ResetDataContainer changes, as it survives reboots
		memset(&rdc, 0, sizeof(rdc));
		rdc.magic = 0x4b;
	} else {
		rdc.last_cause = rdc.cause;
		rdc.cause = 0;
	}

	hw.ledOff(LED_YELLOW);
	hw.ledOff(LED_INTERNAL);

	if(!hw.ledOn(LED_GREEN)) {
		hw.ledOn(LED_INTERNAL);
	}
	#if defined(ESP32)
	if(updater.relocateOrRepartitionIfNecessary()) {
		rdc.cause = REBOOT_CAUSE_REPARTITION;
		delay(250);
		ESP.restart();
		return;
	}
	#endif
	hw.ledOff(LED_GREEN);
	hw.ledOff(LED_INTERNAL);

	hw.ledFlashBlocking(LED_INTERNAL, 1);
	hw.ledFlashBlocking(LED_RED, 1);
	hw.ledFlashBlocking(LED_YELLOW, 1);
	hw.ledFlashBlocking(LED_GREEN, 1);
	hw.ledFlashBlocking(LED_BLUE, 1);

	WiFi.disconnect(true);
	WiFi.softAPdisconnect(true);
	WiFi.mode(WIFI_OFF);

	UpgradeInformation upinfo;
	if(config.getUpgradeInformation(upinfo)) {
		updater.setUpgradeInformation(upinfo);
	}
	updater.setFirmwareChannel(sysConfig.firmwareChannel);
	yield();

	bool hasFs = false;
#if defined(ESP32)
	WiFi.onEvent(WiFiEvent);
	debugD_P(PSTR("ESP32 LittleFS"));
	hasFs = LittleFS.begin();
	if(!hasFs) {
		debugD_P(PSTR(" formatting"));
		hasFs = LittleFS.begin(true);
	}
	debugD_P(PSTR(" size: %lu, used: %lu"), LittleFS.totalBytes(), LittleFS.usedBytes());
#else
	debugD_P(PSTR("ESP8266 LittleFS"));
	hasFs = LittleFS.begin();
#endif
	yield();


	if(hasFs) {
		#if defined(ESP8266)
			LittleFS.gc();
			if(!LittleFS.check()) {
				debugW_P(PSTR("LittleFS filesystem error"));
				if(!LittleFS.format()) {
					debugE_P(PSTR("Unable to format broken filesystem"));
				}
			}
		#endif

		if(LittleFS.exists(FILE_FIRMWARE_DELETE)) {
			LittleFS.remove(FILE_FIRMWARE_DELETE);
		} else if(LittleFS.exists(FILE_CFG)) {
			debugI_P(PSTR("Found config"));
			configFileParse();
			debugI_P(PSTR("Config update complete, restarting"));
			Debug.flush();
			rdc.cause = REBOOT_CAUSE_CONFIG_FILE_UPDATE;
			delay(250);
			ESP.restart();
			return;
		}
	}
	yield();

	if(config.hasConfig()) {
		config.print(&Debug);
		connectToNetwork();
		ds.load();
	} else {
		debugI_P(PSTR("No configuration, booting AP"));
		toggleSetupMode();
	}

	PriceServiceConfig price;
	if(config.getPriceServiceConfig(price)) {
		ps = new PriceService(&Debug);
		ps->setup(price);
		ws.setPriceService(ps);
	}
	ws.setPriceSettings(price.area, price.currency);
	ea.setCurrency(price.currency);

	EnergyAccountingConfig *eac = new EnergyAccountingConfig();
	if(!config.getEnergyAccountingConfig(*eac)) {
		config.clearEnergyAccountingConfig(*eac);
		config.setEnergyAccountingConfig(*eac);
		config.ackEnergyAccountingChange();
	}
	ea.setup(&ds, eac);
	ea.load();
	ea.setPriceService(ps);
	ws.setup(&config, &gpioConfig, &meterState, &ds, &ea, &rtp, &updater);

	ntpRegisterSyncCallback();

	UiConfig ui;
	if(config.getUiConfig(ui)) {
		if(strlen(ui.language) == 0) {
			strcpy(ui.language, "en");
			config.setUiConfig(ui);
		}
		snprintf_P((char*) commonBuffer, BUF_SIZE_COMMON, PSTR("/translations-%s.json"), ui.language);
		if(!LittleFS.exists((char*) commonBuffer)) {
			debugI_P(PSTR("Marking %s for download"), commonBuffer);
			config.setUiLanguageChanged();
		}
	}

	yield();

	#if defined(ESP32)
		esp_task_wdt_init(WDT_TIMEOUT, true);
 		esp_task_wdt_add(NULL);
    #elif defined(ESP8266)
		ESP.wdtEnable(WDT_TIMEOUT * 1000);
	#endif
}

int buttonTimer = 0;
bool buttonActive = false;
unsigned long longPressTime = 5000;
bool longPressActive = false;

unsigned long lastTemperatureRead = 0;
unsigned long lastSysupdate = 0;
#if defined(ESP32)
uint32_t lastDnsRepairs = 0;
#endif
uint64_t lastErrorBlink = 0; 
unsigned long lastVoltageCheck = 0;
int lastError = 0;

bool vccLevel1 = true;
bool vccLevel2 = true;

void loop() {
	unsigned long now = millis();
	unsigned long start = now;
	#if defined(AMS_REMOTE_DEBUG)
	Debug.handle();
	#endif
	unsigned long end = millis();
	if(end - start > SLOW_PROC_TRIGGER_MS) {
		debugW_P(PSTR("Used %dms to handle debug"), end-start);
	}

	handleButton(now);

	hw.ledLoop();
	if(now > 10000 && !hw.ledBusy() && now - lastErrorBlink > 3000) {
		errorBlink();
	}

	#if defined(ESP32)
	if(ch != NULL && ch->getMode() == NETWORK_MODE_WIFI_CLIENT && WiFi.status() == WL_CONNECTED) {
		NetworkConfig network;
		WireGuardConfig wireGuard;
		if(config.getNetworkConfig(network) && !network.ipv6
			&& config.getWireGuardConfig(wireGuard) && wireGuard.enabled) {
			// Configure SNTP before WireGuard switches the default route to the tunnel.
			handleNtp();
		}
	}
	#endif

	// Only do normal stuff if we're not booted into setup mode
	if (!setupMode) {
		if(ch == NULL) {
			networkConnected = false;
		} else if(!ch->isConnected()) {
			if(networkConnected) {
				#if defined(AMS_REMOTE_DEBUG)
				Debug.stop();
    			#endif

				MDNS.end();
				if(mqttHandler != NULL) {
					mqttHandler->disconnect();
				}
				#if defined(CUSTOM_MQTT_HOST)
				if(customMqttHandler != NULL) {
					customMqttHandler->disconnect();
				}
				#endif
			}
			networkConnected = false;
			connectToNetwork();
		} else {
			if(!networkConnected) {
				postConnect();
			}

			#if defined(ESP32)
			dnsGuardEnforce();
			if(dnsGuardRepairs() != lastDnsRepairs) {
				lastDnsRepairs = dnsGuardRepairs();
				debugI_P(PSTR("Had to restore the IPv4 DNS servers (%d)"), lastDnsRepairs);
			}
			#endif

			// Only do these tasks if we have super-smooth voltage
			if(checkVoltageIfNeeded(0.1)) {
				handleNtp();
				#if defined(ESP8266)
					handleMdns();
				#endif
				#if defined(ESP32)
					#if defined(ENERGY_SPEEDOMETER_PASS)
						handleEnergySpeedometer();
					#endif
				#endif
				#if defined(CUSTOM_MQTT_HOST)
					handleCustomMqtt();
				#endif

				// In case of BUS powered meters, we need to be sure voltage is stable before fetching prices. But we refuse to wait forever, so max 30 seconds
				if(now > 30000 || hw.isVoltageOptimal(0.01)) {
					handlePriceService(now);
				}

				#if defined(AMS_CLOUD)
					handleCloud();
				#endif
				handleUiLanguage();
				vccLevel1 = true;
			} else if(vccLevel1) {
				vccLevel1 = false;
				debugW_P(PSTR("Vcc below level 1"));
			}

			unsigned long communicationTime = 0;
			// Only do these task if we have smooth voltage
			if(checkVoltageIfNeeded(0.2)) {
				communicationTime += handleMqtt();
				vccLevel2 = true;
			} else if(vccLevel2) {
				vccLevel2 = false;
				debugW_P(PSTR("Vcc below level 2"));
			}
			
			communicationTime += handleWebserver();
			if(communicationTime > 25 && updater.getProgress() >= 0) {
				debugI_P(PSTR("Communication is active (%dms), forcing updater to wait"), communicationTime);
			} else {
				handleUpdater();
			}

			#if defined(ESP32)
			// At this point, if the voltage is not optimal, disconnect from WiFi to preserve power
			if(!checkVoltageIfNeeded(0.35)) {
				if(WiFi.getMode() == WIFI_STA) {
					debugW_P(PSTR("Vcc dropped below limit, disconnecting WiFi for 5 seconds to preserve power"));
					ch->disconnect(5000);
				}
			}
			#endif

			#if defined(ZMART_CHARGE)
			if(config.isZmartChargeConfigChanged()) {
				ZmartChargeConfig zcc;
				if(config.getZmartChargeConfig(zcc) && zcc.enabled) {
					if(zcloud == NULL) {
						zcloud = new ZmartChargeCloudConnector(&Debug, (char*) commonBuffer);
					}
					zcloud->setup(zcc.baseUrl, zcc.token);
				} else if(zcloud != NULL) {
					delete zcloud;
					zcloud = NULL;
				}
				ws.setZmartCharge(zcloud);
				config.ackZmartChargeConfig();
			}
			if(zcloud != NULL) {
				zcloud->update(meterState);
				if(zcloud->isConfigChanged()) {
					ZmartChargeConfig zcc;
					if(config.getZmartChargeConfig(zcc)) {
						const char* newBaseUrl = zcloud->getBaseUrl();
						memset(zcc.baseUrl, 0, 64);
						strncpy(zcc.baseUrl, newBaseUrl, sizeof(zcc.baseUrl) - 1);
						config.setZmartChargeConfig(zcc);
						config.ackZmartChargeConfig();
					}
					zcloud->ackConfigChanged();
				}
			}
			#endif
			start = millis();
			handleUiLanguage();
			end = millis();
			if(end-start > SLOW_PROC_TRIGGER_MS) {
				debugW_P(PSTR("Used %dms to handle language update"), end-start);
			}
		}
		handleNetworkWatchdog();
	} else {
		handleSmartConfig();
		if(dnsServer != NULL) {
			dnsServer->processNextRequest();
		}
		ws.loop();
	}

	handleMeterConfig();
	handleEnergyAccounting();

	try {
		start = millis();
		if(readHanPort() || millis64() - meterState.getLastUpdateMillis() > 30000) {
			end = millis();
			if(end - start > SLOW_PROC_TRIGGER_MS) {
				debugW_P(PSTR("Used %dms to read HAN port (true)"), end-start);
			}
			if(checkVoltageIfNeeded(0.1)) {
				handleTemperature(now);
				handleSystem(now);
				handleAnnouncements(now);
			}
			hw.setBootSuccessful(true);
		} else {
			end = millis();
			if(end - start > SLOW_PROC_TRIGGER_MS) {
				debugW_P(PSTR("Used %dms to read HAN port (false)"), end-start);
			}
		}
		if(millis64() - meterState.getLastUpdateMillis() > 1800000 && !ds.isHappy(time(nullptr))) {
			handleClear(now);
		}
	} catch(const std::exception& e) {
		debugE_P(PSTR("Exception in readHanPort (%s)"), e.what());
		meterState.setLastError(METER_ERROR_EXCEPTION);
	}

	delay(10); // Needed for auto modem sleep
	start = millis();
	#if defined(ESP32)
		esp_task_wdt_reset();
	#elif defined(ESP8266)
		ESP.wdtFeed();
	#endif
	yield();

	end = millis();
	if(end-start > SLOW_PROC_TRIGGER_MS) {
		debugW_P(PSTR("Used %dms to feed WDT"), end-start);
	}

	if(end-now > SLOW_PROC_TRIGGER_MS*2) {
		debugW_P(PSTR("loop() used %dms"), end-now);
	}
}

void handleUpdater() {
	unsigned long start = millis();
	updater.loop();
	if(updater.isUpgradeInformationChanged()) {
		UpgradeInformation upinfo;
		updater.getUpgradeInformation(upinfo);
		config.setUpgradeInformation(upinfo);
		config.save();
		updater.ackUpgradeInformationChanged();
		if(mqttHandler != NULL)
			mqttHandler->publishFirmware();
		#if defined(CUSTOM_MQTT_HOST)
		if(customMqttHandler != NULL)
			customMqttHandler->publishFirmware();
		#endif

		if(upinfo.errorCode == AMS_UPDATE_ERR_SUCCESS_SIGNAL) {
			debugW_P(PSTR("Rebooting to firmware version %s"), upinfo.toVersion);
			upinfo.errorCode = AMS_UPDATE_ERR_SUCCESS_CONFIRMED;
			config.setUpgradeInformation(upinfo);
			config.save();
			rdc.cause = REBOOT_CAUSE_FIRMWARE_UPDATE;
			delay(250);
			ESP.restart();
		}
	}
	unsigned long end = millis();
	if(end-start > SLOW_PROC_TRIGGER_MS) {
		debugW_P(PSTR("Used %dms to handle firmware updater"), end-start);
	}
}

void handleNtp() {
	if(config.isNtpChanged()) {
		NtpConfig ntp;
		if(config.getNtpConfig(ntp)) {
			tz = resolveTimezone(ntp.timezone);
			if(ntp.enable && strlen(ntp.server) > 0) {
				strlcpy(ntpServerName, ntp.server, sizeof(ntpServerName));
			} else if(ntp.enable) {
				strcpy(ntpServerName, "pool.ntp.org");
			} else {
				memset(ntpServerName, 0, 64);
			}
			// configTime's 2nd arg is the *incremental* DST shift, not the total
			// summer offset. toLocal(JULY1970)-JULY1970 is the summer offset and
			// toLocal(0) is the standard (winter) offset, so their difference is
			// the DST delta (3600 s in Europe). Passing the full summer offset
			// here double-counted the base offset during DST.
			configTime(tz->toLocal(0), (tz->toLocal(JULY1970)-JULY1970) - tz->toLocal(0), ntpServerName, "", "");
			// The ESP8266 core takes NTP servers from DHCP by default and would
			// replace the configured server at the next lease renewal. On ESP32
			// this is an empty macro, its lwIP is built without DHCP NTP support.
			sntp_servermode_dhcp(0);
			ntpEnabled = ntp.enable;

			ws.setTimezone(tz);
			ds.setTimezone(tz);
			ea.setTimezone(tz);
			ps->setTimezone(tz);
			if(passiveMc != NULL) {
				passiveMc->setTimezone(tz);
			}
		}
	
		config.ackNtpChange();
	}
}

#if defined(ESP8266)
void handleMdns() {
	if(mdnsEnabled) {
		unsigned long start = millis();
		MDNS.update();
		unsigned long end = millis();
		if(end - start > SLOW_PROC_TRIGGER_MS) {
			debugW_P(PSTR("Used %dms to update mDNS"), end-start);
		}
	}
}
#endif

#if defined(ESP32) && defined(ENERGY_SPEEDOMETER_PASS)
void handleEnergySpeedometer() {
	if(sysConfig.energyspeedometer == 7) {
		if(!meterState.getMeterId().isEmpty()) {
			if(energySpeedometer == NULL) {
				config.getUniqueName(energySpeedometerConfig.clientId, 32);
				energySpeedometer = new JsonMqttHandler(energySpeedometerConfig, &Debug, (char*) commonBuffer, &hw, &ds, &updater);
				energySpeedometer->setCaVerification(false);
				ws.setEnergySpeedometer(energySpeedometer);
			}
			if(!energySpeedometer->connected()) {
				lwmqtt_err_t err = energySpeedometer->lastError();
				if(err > 0)
					debugE_P(PSTR("Energyspeedometer connector reporting error (%d)"), err);
				energySpeedometer->connect();
				energySpeedometer->publishSystem(&hw, ps, &ea);
			}
			energySpeedometer->loop();
			delay(10);
		}
	} else if(energySpeedometer != NULL) {
		if(energySpeedometer->connected()) {
			energySpeedometer->disconnect();
			energySpeedometer->loop();
		} else {
			delete energySpeedometer;
			energySpeedometer = NULL;
			ws.setEnergySpeedometer(NULL);
		}
	}
}
#endif

#if defined(CUSTOM_MQTT_HOST)
void handleCustomMqtt() {
	if(meterState.getMeterId().isEmpty()) return;
	if(customMqttHandler == NULL) {
		config.getUniqueName(customMqttConfig.clientId, 32);
		switch(CUSTOM_MQTT_PAYLOAD_FORMAT) {
			case 1:
			case 2:
				customMqttHandler = new RawMqttHandler(customMqttConfig, &Debug, (char*) commonBuffer, &updater);
				break;
			default:
				customMqttHandler = new JsonMqttHandler(customMqttConfig, &Debug, (char*) commonBuffer, &hw, &ds, &updater);
				break;
		}
		customMqttHandler->setCaVerification(CUSTOM_MQTT_CA_VERIFY);
		ws.setCustomMqttHandler(customMqttHandler);
	}
	if(!customMqttHandler->connected()) {
		lwmqtt_err_t err = customMqttHandler->lastError();
		if(err > 0)
			debugE_P(PSTR("Custom MQTT connector reporting error (%d)"), err);
		customMqttHandler->connect();
		customMqttHandler->publishSystem(&hw, ps, &ea);
		if(ps != NULL && ps->hasAnyPrice()) {
			customMqttHandler->publishPrices(ps);
		}
	}
	customMqttHandler->loop();
	delay(10);
}
#endif

#if defined(AMS_CLOUD)
void handleCloud() {
	if(config.isCloudChanged()) {
		CloudConfig cc;
		if(config.getCloudConfig(cc) && cc.enabled) {
			if(cloud == NULL) {
				cloud = new CloudConnector(&Debug);
			}
			NtpConfig ntp;
			config.getNtpConfig(ntp);
			if(cloud->setup(cc, meterConfig, sysConfig, ntp, &hw, &rdc, ps)) {
				config.setCloudConfig(cc);
			}
			cloud->setConnectionHandler(ch);

			PriceServiceConfig price;
			config.getPriceServiceConfig(price);
			cloud->setPriceConfig(price);

			EnergyAccountingConfig *eac = ea.getConfig();
			cloud->setEnergyAccountingConfig(*eac);

			ws.setCloud(cloud);
		} else if(cloud != NULL) {
			delete cloud;
			cloud = NULL;
		}
		config.ackCloudConfig();
	}
	if(cloud != NULL) {
		cloud->update(meterState, ea);
	}
}
#endif

unsigned long handleMqtt() {
	unsigned long start = millis();
	if(!networkConnected) {
		if(mqttHandler != NULL) {
			mqttHandler->disconnect();
		}
	} else if (mqttEnabled || config.isMqttChanged()) {
		if(mqttHandler == NULL || !mqttHandler->connected() || config.isMqttChanged()) {
			if(mqttHandler != NULL && config.isMqttChanged()) {
				mqttHandler->disconnect();
			}
			MQTT_connect();
			config.ackMqttChange();
		}
	} else if(mqttHandler != NULL) {
		mqttHandler->disconnect();
	}

	if(mqttHandler != NULL) {
		mqttHandler->loop();
		if(mqttHandler->isRebootSuggested()) {
			debugW_P(PSTR("Rebooting as suggested by MQTT handler"));
			rdc.cause = REBOOT_CAUSE_MQTT_DISCONNECTED;
			delay(250);
			ESP.restart();
		}
	}
	unsigned long end = millis();
	if(end - start > SLOW_PROC_TRIGGER_MS) {
		debugW_P(PSTR("Used %dms to handle mqtt"), end-start);
	}
	return end-start;
}

unsigned long handleWebserver() {
	unsigned long start = millis();
	ws.loop();
	unsigned long end = millis();
	if(end - start > SLOW_PROC_TRIGGER_MS) {
		debugW_P(PSTR("Used %dms to handle web"), end-start);
	}
	return end-start;
}

void handleNetworkWatchdog() {
	if(ch == NULL || ch->getMode() != NETWORK_MODE_WIFI_CLIENT || updater.getProgress() > 0) {
		return;
	}
	uint64_t now = millis64();

	bool replied;
	if(gatewayPing.finished(replied)) {
		bool wasArmed = networkWatchdog.isArmed();
		uint8_t failedBefore = networkWatchdog.getFailedProbes();
		networkWatchdog.probeFinished(now, replied);
		if(replied && !wasArmed) {
			debugI_P(PSTR("Gateway answers ping, network watchdog is active"));
		} else if(replied && failedBefore > 0) {
			debugI_P(PSTR("Gateway answers ping again"));
		} else if(!replied && wasArmed) {
			debugW_P(PSTR("Gateway did not answer ping (%d in a row)"), networkWatchdog.getFailedProbes());
			if(networkWatchdog.getFailedProbes() == 1 && ch->isConnected()) {
				// Remember where we were when it went quiet, for later diagnostics
				uint8_t* bssid = WiFi.BSSID();
				if(bssid != NULL) memcpy(rdc.wdBssid, bssid, 6);
				rdc.wdChannel = WiFi.channel();
				rdc.wdRssi = WiFi.RSSI();
			}
		}
	}

	if(networkConnected && networkWatchdog.isProbeDue(now)) {
		networkWatchdog.probeStarted(now);
		IPAddress gateway = ch->getGateway();
		if((uint32_t) gateway != 0) {
			gatewayPing.start(gateway);
		}
	}

	switch(networkWatchdog.check(now)) {
		case NETWORK_WATCHDOG_ACTION_RESTART_WIFI:
			debugW_P(PSTR("Gateway has not answered for a while, restarting WiFi"));
			#if defined(ESP32)
			((WiFiClientConnectionHandler*) ch)->allow11b(); // More robust on a marginal link
			#endif
			ch->disconnect(RECONNECT_TIMEOUT);
			break;
		case NETWORK_WATCHDOG_ACTION_REBOOT:
			debugE_P(PSTR("Gateway has not answered for an hour, rebooting"));
			ds.save();
			rdc.cause = REBOOT_CAUSE_NETWORK_UNREACHABLE;
			delay(250);
			ESP.restart();
			break;
	}
}

void handleSmartConfig() {
	if(WiFi.smartConfigDone()) {
		debugI_P(PSTR("Smart config DONE!"));

		NetworkConfig network;
		config.getNetworkConfig(network);
		strlcpy(network.ssid, WiFi.SSID().c_str(), sizeof(network.ssid));
		strlcpy(network.psk, WiFi.psk().c_str(), sizeof(network.psk));
		network.mode = 1;
		network.mdns = true;
		config.setNetworkConfig(network);

		SystemConfig sys;
		config.getSystemConfig(sys);
		sys.userConfigured = true;
		sys.dataCollectionConsent = 0;
		config.setSystemConfig(sys);
		config.save();

		rdc.cause = REBOOT_CAUSE_SMART_CONFIG;
		delay(250);
		ESP.restart();
	}
}

void handleMeterConfig() {
	if(config.isMeterChanged()) {
		config.getMeterConfig(meterConfig);
		if(meterConfig.source == METER_SOURCE_GPIO) {
			switch(meterConfig.parser) {
				case METER_PARSER_PASSIVE:
					if(pulseMc != NULL) {
						delete pulseMc;
						pulseMc = NULL;
					}
					#if defined(AMS_KMP)
					if(kmpMc != NULL) {
						delete(kmpMc);
						kmpMc = NULL;
					}
					#endif
					if(passiveMc == NULL) {
						passiveMc = new PassiveMeterCommunicator(&Debug);
					}
					passiveMc->configure(meterConfig, tz);
					hwSerial = passiveMc->getHwSerial();
					mc = passiveMc;
					break;
				case METER_PARSER_KAMSTRUP:
					if(pulseMc != NULL) {
						delete pulseMc;
						pulseMc = NULL;
					}
					if(passiveMc != NULL) {
						delete(passiveMc);
						passiveMc = NULL;
					}
					#if defined(AMS_KMP)
					if(kmpMc == NULL) {
						kmpMc = new KmpCommunicator(&Debug);
					}
					kmpMc->configure(meterConfig);
					hwSerial = kmpMc->getHwSerial();
					mc = kmpMc;
					#endif
					break;
				case METER_PARSER_PULSE:
					#if defined(AMS_KMP)
					if(kmpMc != NULL) {
						delete(kmpMc);
						kmpMc = NULL;
					}
					#endif
					if(passiveMc != NULL) {
						delete(passiveMc);
						passiveMc = NULL;
					}
					if(pulseMc == NULL) {
						pulseMc = new PulseMeterCommunicator(&Debug);
					}
					pulseMc->configure(meterConfig, tz);
					attachInterrupt(digitalPinToInterrupt(meterConfig.rxPin), onPulse, RISING);

					mc = pulseMc;
					break;
				default:
					debugE_P(PSTR("Unknown meter parser selected: %d"), meterConfig.parser);
			}
			#if defined(ESP32)
				if(hwSerial != NULL) {
					hwSerial->onReceiveError(rxerr);
				}
			#endif
		} else {
			debugE_P(PSTR("Unknown meter source selected: %d"), meterConfig.source);
		}
		ws.setMeterConfig(meterConfig.distributionSystem, meterConfig.mainFuse, meterConfig.productionCapacity);
		ea.setMaxPower(0); // Recalculated from the new fuse on the next frame
		if(mc != NULL && 
			#if defined(AMS_REMOTE_DEBUG)
			Debug.isActive(RemoteDebug::DEBUG)
			#else
			false // Never send debug data 
			#endif
		) {
			mc->setMqttHandlerForDebugging(mqttHandler);
		}
		config.ackMeterChanged();
	}
}

#define TRANSLATION_MAX_SIZE 65536 // Translation files are about 15 kB

// Passes at most limit bytes on to the file. A longer body makes write() fail, which stops writeToStream().
class BoundedFileWriter : public Stream {
public:
	BoundedFileWriter(File& file, size_t limit) : file(file), remaining(limit) {}
	size_t write(uint8_t c) override { return write(&c, 1); }
	size_t write(const uint8_t* buffer, size_t size) override {
		if(size > remaining) {
			exceeded = true;
			return 0;
		}
		size_t written = file.write(buffer, size);
		remaining -= written;
		return written;
	}
	int availableForWrite() override { return exceeded ? 0 : remaining + 1; }
	#if defined(ESP8266)
	bool outputCanTimeout() override { return !exceeded; }
	#endif
	int available() override { return 0; }
	int read() override { return -1; }
	int peek() override { return -1; }
	bool exceeded = false;
private:
	File& file;
	size_t remaining;
};

void handleUiLanguage() {
	unsigned long start = millis();
	if(config.isUiLanguageChanged()) {
		debugD_P(PSTR("Language has changed"));
		if(LittleFS.begin()) {
			UiConfig ui;
			config.getUiConfig(ui);
			if(strlen(ui.language) == 0) {
				debugD_P(PSTR("No language set"));
				return;
			}
			snprintf_P((char*) commonBuffer, BUF_SIZE_COMMON, PSTR("http://hub.amsleser.no/hub/language/%s.json"),
				strlen(ui.language) > 0 ? ui.language : "en"
			);
			HTTPClient http;

			debugI_P(PSTR("Downloading %s"), commonBuffer);
			#if defined(ESP8266)
			WiFiClient client;
			client.setTimeout(5000);
			if(http.begin(client, (char*) commonBuffer)) {
			#elif defined(ESP32)
			if(http.begin((char*) commonBuffer)) {
			#endif
				int status = http.GET();

				#if defined(ESP32)
					esp_task_wdt_reset();
				#elif defined(ESP8266)
					ESP.wdtFeed();
				#endif

				if(status == HTTP_CODE_OK && http.getSize() <= TRANSLATION_MAX_SIZE) {
					snprintf_P((char*) commonBuffer, BUF_SIZE_COMMON, PSTR("/translations-%s.json"), ui.language);
					File file = LittleFS.open((char*) commonBuffer, "w");
					BoundedFileWriter bounded(file, TRANSLATION_MAX_SIZE);
					int written = http.writeToStream(&bounded);
					file.close();
					if(written > 0 && !bounded.exceeded) {
						debugD_P(PSTR("Success (%d written)"), written);
					} else {
						LittleFS.remove((char*) commonBuffer);
						debugW_P(PSTR("Failed to write language '%s' (%d written)"), ui.language, written);
					}
				} else {
					debugW_P(PSTR("Failed to download language '%s'"), ui.language);
				}
				http.end();
			}
		}

		config.ackUiLanguageChange();
	}
	unsigned long end = millis();
	if(end-start > SLOW_PROC_TRIGGER_MS) {
		debugW_P(PSTR("Used %dms to handle language update"), end-start);
	}
}

void handleClear(unsigned long now) {
	time_t ts = time(nullptr);
	tmElements_t tm;
	breakTime(ts, tm);
	if(tm.Minute == 0) {
		AmsData nullData;
		debugI_P(PSTR("Clearing data that have not been updated"));
		ds.update(&nullData, ts);
	}
}

void handleEnergyAccounting() {
	if(config.isEnergyAccountingChanged()) {
		EnergyAccountingConfig *eac = ea.getConfig();
		config.getEnergyAccountingConfig(*eac);
		ea.setup(&ds, eac);
		config.ackEnergyAccountingChange();
		#if defined(AMS_CLOUD)
		if(cloud != NULL) {
			cloud->setEnergyAccountingConfig(*eac);
		}
		#endif
	}
}

// --- MQTT announcements (#1128) ---------------------------------------------
// Service state goes out as a retained snapshot on <topic>/services, and state
// changes as one-shot events on <topic>/event. The snapshot is republished when
// it changes or once a minute so it cannot drift; events fire on transition only.
uint64_t lastServicesPublish = 0;
uint32_t lastServicesSignature = 0;
unsigned long lastServicesCheck = 0;
int8_t lastAnnouncedHanError = 0;
int16_t lastAnnouncedPriceError = 0;
uint64_t lastHanEventMillis = 0;

void announceEvent(const char* event, const char* fields) {
	if(mqttHandler != NULL) mqttHandler->publishEvent(event, fields);
	#if defined(CUSTOM_MQTT_HOST)
	if(customMqttHandler != NULL) customMqttHandler->publishEvent(event, fields);
	#endif
}

// The meter repeated the previous hour's registers (#1119). Report which hour was
// affected and how it was filled in, so a subscriber does not have to
// reverse-engineer the correction out of the history.
void announceHourSubstituted(time_t dataUpdateTime, bool estimated) {
	if(tz == NULL) return;
	tmElements_t affected;
	breakTime(tz->toLocal(dataUpdateTime) - 3600, affected);
	char fields[96];
	snprintf_P(fields, sizeof(fields), PSTR("\"hour\":%d,\"day\":%d,\"fill\":\"%s\""),
		affected.Hour, affected.Day, estimated ? "estimate" : "split");
	announceEvent("hourly_data_substituted", fields);
}

void handleAnnouncements(unsigned long now) {
	if(mqttHandler == NULL || !mqttHandler->connected()) return;

	// HAN transitions. The raw error code travels with the event rather than being
	// mapped to a category here - the codes are already documented and translated
	// for the UI, so a second mapping would only drift.
	// getLastError() already debounces (three consecutive failures before it
	// reports), but an intermittent meter could still alternate. Rate limit so a
	// flapping port announces its latest state rather than every intermediate one.
	int8_t hanError = meterState.getLastError();
	if(hanError != lastAnnouncedHanError && millis64() - lastHanEventMillis > 30000) {
		char fields[32];
		snprintf_P(fields, sizeof(fields), PSTR("\"code\":%d"), hanError);
		if(hanError == 0) {
			announceEvent("han_restored", fields);
		} else if(hanError == METER_ERROR_NO_DATA) {
			announceEvent("han_no_data", fields);
		} else if(hanError == METER_ERROR_UNKNOWN_DATA || hanError < 0) {
			// Frames arrive but cannot be turned into data: a wrong encryption key,
			// a meter config mismatch or a corrupt payload (#1241, #1245).
			announceEvent("han_undecodable", fields);
		} else {
			announceEvent("han_error", fields);
		}
		lastAnnouncedHanError = hanError;
		lastHanEventMillis = millis64();
	}

	// Price service transitions.
	int16_t priceError = ps == NULL ? 0 : ps->getLastError();
	if(priceError != lastAnnouncedPriceError) {
		char fields[32];
		snprintf_P(fields, sizeof(fields), PSTR("\"code\":%d"), priceError);
		announceEvent(priceError == 0 ? "price_ok" : "price_error", fields);
		lastAnnouncedPriceError = priceError;
	}

	// Building the snapshot allocates, so do it at most every five seconds. The
	// transitions above are plain integer reads and stay on every call.
	if(now - lastServicesCheck < 5000) return;
	lastServicesCheck = now;

	ServiceStatusContext svc;
	svc.config = &config;
	svc.meterState = &meterState;
	svc.ps = ps;
	svc.mqttHandler = mqttHandler;
	svc.mqttEnabled = mqttEnabled;
	#if defined(CUSTOM_MQTT_HOST)
	svc.customMqttHandler = customMqttHandler;
	#endif
	#if defined(ESP32) && defined(ENERGY_SPEEDOMETER_PASS)
	svc.energySpeedometer = energySpeedometer;
	#endif
	#if defined(AMS_CLOUD)
	svc.cloud = cloud;
	#endif
	#if defined(ZMART_CHARGE)
	svc.zcloud = zcloud;
	#endif
	String services = AmsJsonGenerator::generateServicesJson(svc);
	uint32_t sig = 2166136261u; // FNV-1a, just to detect change without keeping the string
	for(const char* c = services.c_str(); *c != '\0'; c++) {
		sig = (sig ^ (uint8_t) *c) * 16777619u;
	}

	uint64_t ms = millis64();
	if(sig == lastServicesSignature && ms - lastServicesPublish < 60000) return;

	char payload[512];
	snprintf_P(payload, sizeof(payload), PSTR("{\"services\":[%s]}"), services.c_str());
	if(mqttHandler->publishServices(payload)) {
		lastServicesSignature = sig;
		lastServicesPublish = ms;
	}
	#if defined(CUSTOM_MQTT_HOST)
	if(customMqttHandler != NULL) customMqttHandler->publishServices(payload);
	#endif
}

void handleSystem(unsigned long now) {
	if(config.isSystemConfigChanged()) {
		config.getSystemConfig(sysConfig);
		config.ackSystemConfigChanged();
		updater.setFirmwareChannel(sysConfig.firmwareChannel);
	}

	unsigned long start, end;
	if(now - lastSysupdate > 60000) {
		start = millis();
		if(WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
			if(mqttHandler != NULL) {
				mqttHandler->publishSystem(&hw, ps, &ea);
				mqttHandler->publishFirmware();
			}
			#if defined(ESP32) && defined(ENERGY_SPEEDOMETER_PASS)
			if(energySpeedometer != NULL) {
				energySpeedometer->publishSystem(&hw, ps, &ea);
			}
			#endif
			#if defined(CUSTOM_MQTT_HOST)
			if(customMqttHandler != NULL) {
				customMqttHandler->publishSystem(&hw, ps, &ea);
				customMqttHandler->publishFirmware();
			}
			#endif
		}
		lastSysupdate = now;
		end = millis();
		if(end - start > SLOW_PROC_TRIGGER_MS) {
			debugW_P(PSTR("Used %dms to send system update to MQTT"), end-start);
		}
	}
}

void handleTemperature(unsigned long now) {
	unsigned long start, end;
	if(now - lastTemperatureRead > 15000) {
		start = millis();
		if(hw.updateTemperatures()) {
			lastTemperatureRead = now;

			if(mqttHandler != NULL && WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
				mqttHandler->publishTemperatures(&config, &hw);
			}
			#if defined(CUSTOM_MQTT_HOST)
			if(customMqttHandler != NULL && WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
				customMqttHandler->publishTemperatures(&config, &hw);
			}
			#endif
		}
		end = millis();
		if(end - start > SLOW_PROC_TRIGGER_MS) {
			debugW_P(PSTR("Used %dms to update temperature"), end-start);
		}
	}
}

void handlePriceService(unsigned long now) {
	try {
		unsigned long start, end;
		if(ps != NULL && ntpEnabled) {
			start = millis();
			if(ps->loop()) {
				end = millis();
				if(end - start > SLOW_PROC_TRIGGER_MS) {
					debugW_P(PSTR("Used %dms to update prices"), end-start);
				}

				start = millis();
				if(mqttHandler != NULL) {
					mqttHandler->publishPrices(ps);
				}
				#if defined(CUSTOM_MQTT_HOST)
				if(customMqttHandler != NULL) {
					customMqttHandler->publishPrices(ps);
				}
				#endif
				end = millis();
				if(end - start > SLOW_PROC_TRIGGER_MS) {
					debugW_P(PSTR("Used %dms to publish prices to MQTT"), end-start);
				}
			} else {
				end = millis();
				if(end - start > SLOW_PROC_TRIGGER_MS) {
					debugW_P(PSTR("Used %dms to handle price API"), end-start);
				}
			}
		}
		
		if(config.isPriceServiceChanged()) {
			PriceServiceConfig price;
			if(config.getPriceServiceConfig(price)) {
				if(ps == NULL) {
					ps = new PriceService(&Debug);
					ea.setPriceService(ps);
					ws.setPriceService(ps);
					#if defined(_CLOUDCONNECTOR_H)
					if(cloud != NULL) {
						cloud->setPriceConfig(price);
					}
					#endif
				}
				// Kept alive even when fetching is disabled, as it also holds the fixed prices
				ps->setup(price);
			} else if(ps != NULL) {
				delete ps;
				ps = NULL;
				ws.setPriceService(NULL);
				ea.setPriceService(NULL);
			}
			ws.setPriceSettings(price.area, price.currency);
			config.ackPriceServiceChange();
			ea.setCurrency(price.currency);
		}
	} catch(const std::exception& e) {
		debugE_P(PSTR("Exception in PriceService loop (%s)"), e.what());
	}
}

void handleButton(unsigned long now) {
	if(gpioConfig.apPin != 0xFF) {
		if (digitalRead(gpioConfig.apPin) == LOW) {
			if (buttonActive == false) {
				buttonActive = true;
				buttonTimer = now;
			}

			if ((now - buttonTimer > longPressTime) && (longPressActive == false)) {
				longPressActive = true;
				debugD_P(PSTR("Button was held, triggering setup mode"));
				toggleSetupMode();
			}
		} else {
			if (buttonActive == true) {
				if (longPressActive == true) {
					longPressActive = false;
				} else {
					// Single press action
					debugD_P(PSTR("Button was clicked, no action configured"));
				}
				buttonActive = false;
			}
		}
	}
}

void errorBlink() {
	if(lastError == 3)
		lastError = 0;
	lastErrorBlink = millis64();
	if(setupMode) return;
	while(lastError < 3) {
		switch(lastError++) {
			case 0:
				if(lastErrorBlink - meterState.getLastUpdateMillis() > 30000) {
					uint64_t lastFrame = mc == NULL ? 0 : mc->getLastFrameMillis();
					if(lastFrame > 0 && lastErrorBlink - lastFrame < 30000) {
						// Frames keep arriving, so meter and wiring are fine. Something
						// further in (decryption, parsing) is failing instead.
						debugW_P(PSTR("HAN frames received, but no data could be decoded, single blink"));
						if(meterState.getLastError() == 0) meterState.setLastError(METER_ERROR_UNKNOWN_DATA);
					} else {
						debugW_P(PSTR("No HAN data received last 30s, single blink"));
						if(meterState.getLastError() == 0) meterState.setLastError(METER_ERROR_NO_DATA);
					}
					hw.ledFlash(LED_RED, 1, false, true); // If no usable message from AMS in 30 sec, slow blink once
					return;
				}
				break;
			case 1:
				if(mqttHandler != NULL && mqttHandler->lastError() != 0) {
					debugW_P(PSTR("MQTT connection not available, double blink"));
					hw.ledFlash(LED_RED, 2, false, true); // If MQTT error, slow blink twice
					return;
				}
				break;
			case 2:
				if(WiFi.getMode() == WIFI_STA && WiFi.status() != WL_CONNECTED) {
					debugW_P(PSTR("WiFi not connected, tripe blink"));
					hw.ledFlash(LED_RED, 3, false, true); // If WiFi not connected, slow blink three times
					return;
				}
				break;
		}
	}
}

unsigned long lastConnectRetry = 0;

void connectToNetwork() {
	if(lastConnectRetry > 0 && (millis() - lastConnectRetry) < 10000) {
		delay(50);
		return;
	}
	lastConnectRetry = millis();
	if(!checkVoltageIfNeeded(0.1) && (millis() - lastConnectRetry) < 60000) {
		debugW_P(PSTR("Voltage is not high enough to reconnect"));
		return;
	}
	NetworkConfig network;
	if(config.getNetworkConfig(network)) {
		if(network.mode == 0 || network.mode > 3) network.mode = NETWORK_MODE_WIFI_CLIENT;
		#if defined(ESP32)
		WireGuardConfig wireGuard;
		config.getWireGuardConfig(wireGuard);
		if(wireGuard.enabled && (network.mode != NETWORK_MODE_WIFI_CLIENT || network.ipv6)) {
			debugE_P(PSTR("WireGuard requires Wi-Fi client mode with IPv6 disabled; refusing unprotected connection"));
			if(ch != NULL) {
				ch->disconnect(0);
				delete ch;
				ch = NULL;
			}
			return;
		}
		#endif
		if(ch != NULL && ch->getMode() != network.mode) {
			delete ch;
			ch = NULL;
		}
		switch(network.mode) {
			case NETWORK_MODE_WIFI_CLIENT:
				if(ch == NULL) {
					ch = new WiFiClientConnectionHandler(&Debug);
				}
				break;
			case NETWORK_MODE_WIFI_AP:
				if(ch == NULL) {
					ch = new WiFiAccessPointConnectionHandler(&Debug);
				}
				break;
			case NETWORK_MODE_ETH_CLIENT:
				if(ch == NULL) {
					ch = new EthernetConnectionHandler(&Debug);
				}
				break;
			default:
				setupMode = false;
				toggleSetupMode();
		}
		#if defined(ESP32)
		dnsGuardSetIpv6Allowed(network.ipv6);
		#endif
		#if defined(ESP32)
		if(network.mode == NETWORK_MODE_WIFI_CLIENT) {
			config.getWireGuardConfig(wireGuard);
			((WiFiClientConnectionHandler*) ch)->setWireGuardConfig(wireGuard);
		}
		#endif
		ch->connect(network, sysConfig);
		ws.setConnectionHandler(ch);
		#if defined(_CLOUDCONNECTOR_H)
		if(cloud != NULL)
			cloud->setConnectionHandler(ch);
		#endif
	} else {
		setupMode = false;
		toggleSetupMode();
	}
}

void toggleSetupMode() {
	if(!hw.ledOn(LED_YELLOW)) {
		hw.ledOn(LED_INTERNAL);
	}
	if(dnsServer != NULL) {
		dnsServer->stop();
	}
	WiFi.stopSmartConfig();
	WiFi.disconnect(true);
	WiFi.softAPdisconnect(true);
	WiFi.mode(WIFI_OFF);
	delay(10);
	yield();

	if (!setupMode || !config.hasConfig()) {
		debugI_P(PSTR("Entering setup mode"));

		//wifi_softap_set_dhcps_offer_option(OFFER_ROUTER, 0); // Disable default gw

		/* Example code to set captive portal option in DHCP
		auto& server = WiFi.softAPDhcpServer();
		server.onSendOptions([](const DhcpServer& server, auto& options) {
			// Captive Portal URI
			const IPAddress gateway = netif_ip4_addr(server.getNetif());
			const String captive = F("http://") + gateway.toString();
			options.add(114, captive.c_str(), captive.length());
		});
		*/

		WiFi.mode(WIFI_AP_STA);
		#if defined(ESP32) && defined(AMS2MQTT_SC_KEY)
		WiFi.beginSmartConfig(SC_TYPE_ESPTOUCH_V2, AMS2MQTT_SC_KEY);
		#else
		WiFi.beginSmartConfig();
		#endif

		char ssid[32];
		if(sysConfig.vendorConfigured) {
			// Use the standard SSID if the vendor has configured the device
			strcpy_P(ssid, PSTR("AMS2MQTT"));
		} else {
			// If not vendor configured, use a unique SSID to avoid conflicts if multiple devices are in setup mode at the same time
			config.getUniqueName(ssid, 32);
		}
		uint8_t debugLevel = RemoteDebug::INFO;
		#if defined(DEBUG_MODE)
			debugLevel = RemoteDebug::VERBOSE;
		#endif
		WiFi.softAP(ssid);
		Debug.setSerialEnabled(true);
		Debug.begin(F("192.168.4.1"), 23, debugLevel);
		debugI_P(PSTR("SSID: %s"), ssid);

		if(dnsServer == NULL) {
			dnsServer = new DNSServer();
		}
		dnsServer->setErrorReplyCode(DNSReplyCode::NoError);
		dnsServer->start(53, PSTR("*"), WiFi.softAPIP());
		setupMode = true;

		hw.setBootSuccessful(false);
		if(gpioConfig.ledDisablePin != 0xFF) {
			digitalWrite(gpioConfig.ledDisablePin, LOW);
		}
	} else {
		debugI_P(PSTR("Exiting setup mode"));
		if(dnsServer != NULL) {
			delete dnsServer;
			dnsServer = NULL;
		}
		connectToNetwork();
		setupMode = false;
		delay(500);
		if(!hw.ledOff(LED_YELLOW)) {
			hw.ledOff(LED_INTERNAL);
		}
		hw.setBootSuccessful(true);
	}
}

bool readHanPort() {
	if(mc == NULL) return false;
	if(pulseMc != NULL) {
		pulseMc->onPulse(pulses);
		pulses = 0;
		if(meterState.getListType() < 3) {
			time_t now = time(nullptr);
			if(now > FirmwareVersion::BuildEpoch) {
				ImpulseAmsData init = ImpulseAmsData(ds.getEstimatedImportCounter());
				meterState.apply(init);
			}
		}
	}
	if(!mc->loop()) {
		meterState.setLastError(mc->getLastError());
		return false;
	}
	if(mc->isConfigChanged()) {
		mc->getCurrentConfig(meterConfig);
		debugI_P(PSTR("Meter configuration based on auto-detect"));
		config.setMeterConfig(meterConfig);
		mc->ackConfigChanged();
	}
	meterState.setLastError(mc->getLastError());

	AmsData* data = mc->getData(meterState);

	if(data != NULL) {
		if(data->getListType() > 0) {
			handleDataSuccess(data);
		} else {
			meterState.setLastError(METER_ERROR_UNKNOWN_DATA);
		}
		delete data;
	}
	// After the data has been handled, not while the frame was read and decoded
	mc->publishDebugFrames();
	yield();
	return true;
}

void handleDataSuccess(AmsData* data) {
	if(!setupMode && !hw.ledFlash(LED_GREEN, 1))
		hw.ledFlash(LED_INTERNAL, 1);

	// Some meters publish a stale accumulated register at the whole hour
	// (#1119). Decide that once, here, so the MQTT handlers and the data
	// storage below all see the same verdict on this packet.
	data->setCounterStale(meterState.isStaleCounter(*data));
	if(data->isCounterStale()) {
		debugW_P(PSTR("Meter energy register did not advance although power was measured"));
	}

	if(mqttHandler != NULL && checkVoltageIfNeeded(0.2)) {
		#if defined(ESP32)
			esp_task_wdt_reset();
		#elif defined(ESP8266)
			ESP.wdtFeed();
		#endif
		yield();
		mqttHandler->publish(data, &meterState, &ea, ps);
	}
	#if defined(ESP32) && defined(ENERGY_SPEEDOMETER_PASS)
	if(energySpeedometer != NULL && checkVoltageIfNeeded(0.1)) {
		energySpeedometer->publish(&meterState, &meterState, &ea, ps);
	}
	#endif
	#if defined(CUSTOM_MQTT_HOST)
	if(customMqttHandler != NULL && checkVoltageIfNeeded(0.1)) {
		customMqttHandler->publish(data, &meterState, &ea, ps);
	}
	#endif

	// Seed the system clock from the meter only ONCE, at boot before NTP has
	// synced. Without this guard, if time() ever regresses below BuildEpoch
	// again mid-uptime (e.g. RAM corruption), the meter timestamp — which for
	// some meters is decoded with a known offset error — would permanently
	// overwrite a good clock and corrupt day/hour accounting until reboot.
	static bool clockSeededFromMeter = false;
	time_t now = time(nullptr);
	time_t meterTime = data->getMeterTimestamp();
	if(!clockSeededFromMeter && now < FirmwareVersion::BuildEpoch && data->getListType() >= 3) {
		if(meterTime > FirmwareVersion::BuildEpoch) {
			debugI_P(PSTR("Using timestamp from meter"));
			now = meterTime;
		} else if(data->getPackageTimestamp() > FirmwareVersion::BuildEpoch) {
			debugI_P(PSTR("Using timestamp from meter (DLMS)"));
			now = data->getPackageTimestamp();
		}
		if(now > FirmwareVersion::BuildEpoch) {
			timeval tv { now, 0};
			settimeofday(&tv, nullptr);
			clockSeededFromMeter = true;
		}
	}

	bool wasCounterEstimated = meterState.isCounterEstimated();
	meterState.apply(*data);
	rtp.update(meterState);

	time_t dataUpdateTime = now;
	if(abs(now - meterTime) < 300) {
		// If the meter timestamp is close to our internal clock, use meter timestamp, because that is best for data tracking
		dataUpdateTime = meterTime;
	}

	tmElements_t tm, mtm;
	breakTime(now, tm);
	breakTime(meterTime, mtm);

	bool saveData = false;
	if(!ds.isHappy(dataUpdateTime) && dataUpdateTime > FirmwareVersion::BuildEpoch) { // Must use "isHappy()" in case day state gets reset and lastTimestamp is "now"
		debugD_P(PSTR("READY to update (internal clock %02d:%02d:%02d UTC, meter clock: %02d:%02d:%02d, list type %d, est: %d, using clock: %d)"), tm.Hour, tm.Minute, tm.Second, mtm.Hour, mtm.Minute, mtm.Second, data->getListType(), wasCounterEstimated, dataUpdateTime == now);
		tmElements_t dtm;
		breakTime(dataUpdateTime, dtm);
		if(dtm.Minute < 1 && data->getListType() >= 3) {
			if(data->isCounterStale()) {
				// The register value in this packet is a repeat of the previous
				// hour, so it cannot be stored. Once the device has been up for
				// an hour the integrated estimate in meterState covers the whole
				// hour, so store that instead: the next hour's delta is then
				// measured against the estimate, so the two-hour total still
				// closes exactly on the meter's own register and any estimation
				// error is absorbed by the second hour. Before that there is no
				// reliable baseline, so store nothing and let the next whole hour
				// fall into the storage average branch, which distributes the
				// two-hour delta evenly across both hours.
				//
				// If the estimate overshoots by more than the whole of the next
				// hour's consumption, AmsDataStorage's existing "day.activeImport
				// > importCounter" guard catches it: that hour is stored as 0 and
				// the counter snaps back to the meter's register. Bounded, and it
				// heals on the following hour.
				if(millis64() >= 3600000 && meterState.isCounterEstimated()) {
					debugW_P(PSTR("Updating data storage using estimated data"));
					saveData = ds.update(&meterState, dataUpdateTime);
					announceHourSubstituted(dataUpdateTime, true);
				} else {
					debugW_P(PSTR("No usable estimate for this hour, leaving it to the next reading"));
					announceHourSubstituted(dataUpdateTime, false);
				}
			} else {
				debugD_P(PSTR("Updating data storage using actual data"));
				saveData = ds.update(data, dataUpdateTime);
			}

			#if defined(_CLOUDCONNECTOR_H)
			if(saveData && cloud != NULL) cloud->forceUpdate();
			#endif
		} else if(dtm.Minute == 1) {
			debugW_P(PSTR("Did not receive necessary data for previous hour, clearing"));
			AmsData nullData;
			saveData = ds.update(&nullData, dataUpdateTime);
		}
		if(saveData) {
			debugI_P(PSTR("Saving data"));
			if(!ds.save()) {
				debugW_P(PSTR("Unable to save data storage"));
			}
		}
	} else {
		debugD_P(PSTR("NOT Ready to update (internal clock %02d:%02d:%02d UTC, meter clock: %02d:%02d:%02d, list type %d, est: %d)"), tm.Hour, tm.Minute, tm.Second, mtm.Hour, mtm.Minute, mtm.Second, data->getListType(), wasCounterEstimated);
	}

	// Phases are only known from list 2 on, as for the dashboard's max power
	if(meterState.getListType() > 1 && meterConfig.mainFuse > 0 && meterConfig.distributionSystem > 0) {
		ea.setMaxPower(fuseCapacityW(meterConfig.distributionSystem, meterConfig.mainFuse, meterState.isThreePhase(), meterState.isTwoPhase()));
	}
	if(ea.update(dataUpdateTime, data->getLastUpdateMillis(), data->getListType(), data->getActiveImportPower(), data->getActiveExportPower())) {
		debugI_P(PSTR("Saving energy accounting"));
		if(!ea.save()) {
			debugW_P(PSTR("Unable to save energy accounting"));
		}
	}
}

void postConnect() {
	networkConnected = true;

	NetworkConfig network;
	ch->getCurrentConfig(network);
	if(ch->isConfigChanged()) {
		config.setNetworkConfig(network);
	}
	WebConfig web;
	#if defined(AMS_REMOTE_DEBUG)
	if(config.getWebConfig(web) && web.security > 0) {
		Debug.setPassword(web.password);
	}
	DebugConfig debug;
	if(config.getDebugConfig(debug)) {
		Debug.begin(network.hostname, debug.serial || debug.telnet ? (uint8_t) debug.level : RemoteDebug::WARNING); // I don't know why, but ESP8266 stops working after a while if ERROR level is set
		if(!debug.telnet) {
			Debug.stop();
		}
		if(mc != NULL && 
			#if defined(AMS_REMOTE_DEBUG)
			Debug.isActive(RemoteDebug::DEBUG)
			#else
			false // Never send debug data 
			#endif
		) {
			mc->setMqttHandlerForDebugging(mqttHandler);
		}
	} else {
		Debug.stop();
	}
	#endif
	mdnsEnabled = false;
	if(strlen(network.hostname) > 0 && network.mdns) {
		debugD_P(PSTR("mDNS is enabled, using host: %s"), network.hostname);
		if(MDNS.begin(network.hostname)) {
			mdnsEnabled = true;
			MDNS.addService(F("http"), F("tcp"), 80);
		} else {
			debugE_P(PSTR("Failed to set up mDNS!"));
		}
	}

	MqttConfig mqttConfig;
	if(config.getMqttConfig(mqttConfig)) {
		mqttEnabled = strlen(mqttConfig.host) > 0;
		ws.setMqttEnabled(mqttEnabled);
	}

	sprintf_P((char*) commonBuffer, PSTR("AMS reader %s"), network.hostname);

	SSDP.setSchemaURL("ssdp/schema.xml");
	SSDP.setHTTPPort(80);
	SSDP.setName((char*) commonBuffer);
	//SSDP.setSerialNumber("0");
	SSDP.setURL("/");
	SSDP.setModelName("AMS reader");
	//SSDP.setModelNumber("929000226503");
	SSDP.setModelURL("https://amsleser.no");
	SSDP.setManufacturer("Utilitech AS");
	SSDP.setManufacturerURL("http://amsleser.no");
	SSDP.setDeviceType("rootdevice");
	sprintf_P((char*) commonBuffer, PSTR("amsreader/%s"), FirmwareVersion::VersionString);
	#if defined(ESP32)
	SSDP.setModelDescription("Device to read data from electric smart meters");
	SSDP.setServerName((char*) commonBuffer);
	//SSDP.setUUID("");
	SSDP.setIcons(  "<icon>"
					"<mimetype>image/svg+xml</mimetype>"
					"<height>48</height>"
					"<width>48</width>"
					"<depth>24</depth>"
					"<url>favicon.svg</url>"
					"</icon>");
	#endif
	SSDP.setInterval(300);
	SSDP.begin();
}


unsigned long lastMqttRetry = -20000;
void MQTT_connect() {
	if(millis() - lastMqttRetry < (config.isMqttChanged() ? 5000 : 30000)) {
		yield();
		return;
	}
	lastMqttRetry = millis();

	MqttConfig mqttConfig;
	if(!config.getMqttConfig(mqttConfig) || strlen(mqttConfig.host) == 0) {
		debugW_P(PSTR("No MQTT config"));
		ws.setMqttEnabled(false);
		mqttEnabled = false;
		return;
	}
	mqttEnabled = true;
	ws.setMqttEnabled(true);

	if(mqttHandler != NULL) {
		mqttHandler->disconnect();
		if(mqttHandler->getFormat() != mqttConfig.payloadFormat) {
			delete mqttHandler;
			mqttHandler = NULL;
			mc->setMqttHandlerForDebugging(NULL);
		} else if(config.isMqttChanged()) {
			mqttHandler->setConfig(mqttConfig);
			switch(mqttConfig.payloadFormat) {
				case 3: {
					DomoticzConfig domo;
					config.getDomoticzConfig(domo);
					DomoticzMqttHandler* dmh = (DomoticzMqttHandler*) mqttHandler;
					dmh->setDomoticzConfig(domo);
					break;
				}
				case 4: {
					HomeAssistantConfig haconf;
					config.getHomeAssistantConfig(haconf);
					NetworkConfig network;
					config.getNetworkConfig(network);
					HomeAssistantMqttHandler* hamh = (HomeAssistantMqttHandler*) mqttHandler;
					hamh->setHomeAssistantConfig(haconf, network.hostname);
					break;
				}
			}
		}
	}

	if(mqttHandler == NULL) {
		switch(mqttConfig.payloadFormat) {
			case 0:
			case 5:
			case 6:
				mqttHandler = new JsonMqttHandler(&config, &Debug, (char*) commonBuffer, &hw, &ds, &updater);
				break;
			case 1:
			case 2:
				mqttHandler = new RawMqttHandler(mqttConfig, &Debug, (char*) commonBuffer, &updater);
				break;
			case 3:
				DomoticzConfig domo;
				config.getDomoticzConfig(domo);
				mqttHandler = new DomoticzMqttHandler(mqttConfig, &Debug, (char*) commonBuffer, domo, &updater);
				break;
			case 4:
				HomeAssistantConfig haconf;
				config.getHomeAssistantConfig(haconf);
				NetworkConfig network;
				config.getNetworkConfig(network);
				mqttHandler = new HomeAssistantMqttHandler(mqttConfig, &Debug, (char*) commonBuffer, sysConfig.boardType, haconf, &hw, &updater, network.hostname);
				break;
			case 255:
				mqttHandler = new PassthroughMqttHandler(mqttConfig, &Debug, (char*) commonBuffer, &updater);
				mc->setMqttHandlerForDebugging(mqttHandler);
				break;
		}
	}
	ws.setMqttHandler(mqttHandler);
	if(mc != NULL && 
		#if defined(AMS_REMOTE_DEBUG)
		Debug.isActive(RemoteDebug::DEBUG)
		#else
		false // Never send debug data 
		#endif
	) {
		mc->setMqttHandlerForDebugging(mqttHandler);
	}

	if(mqttHandler != NULL) {
		mqttHandler->setResetDataContainer(&rdc);
		mqttHandler->setDataStorage(&ds);
		mqttHandler->setMeterState(&meterState);
		mqttHandler->connect();
		mqttHandler->publishSystem(&hw, ps, &ea);
		if(ps != NULL && ps->hasAnyPrice()) {
			mqttHandler->publishPrices(ps);
		}
	}
}

String getSplit(String input, int index) {
	char separator = ' ';
	String ret = input;
	ret.trim();
	for(int i = 0; i < index; i++) {
		int pos = ret.indexOf(separator);
		if(pos == -1) {
			return "";
		}
		ret = ret.substring(pos+1);
	}
	ret = ret.substring(0, ret.indexOf(separator));
	ret.trim();
	return ret;
}

void configFileParse() {
	debugD_P(PSTR("Parsing config file"));

	if(!LittleFS.exists(FILE_CFG)) {
		debugW_P(PSTR("Config file does not exist"));
		return;
	}

	File file = LittleFS.open(FILE_CFG, (char*) "r");

	bool lSys = false;
	bool lNetwork = false;
	bool lMqtt = false;
	bool lWeb = false;
	bool lMeter = false;
	bool lGpio = false;
	bool lDomo = false;
	bool lHa = false;
	bool lNtp = false;
	bool lPrice = false;
	bool lEac = false;
	#if defined(ESP32)
	bool lWireGuard = false;
	#endif
	bool sEa = false;
	bool sDs = false;

	ds.load();

	SystemConfig sys;
	NetworkConfig network;
	MqttConfig mqtt;
	WebConfig web;
	MeterConfig meter;
	GpioConfig gpio;
	DomoticzConfig domo;
	HomeAssistantConfig haconf;
	NtpConfig ntp;
	PriceServiceConfig price;
	EnergyAccountingConfig eac;
	#if defined(ESP32)
	WireGuardConfig wireGuard;
	#endif
	uint8_t priceModifierCount = 0;

	size_t size;
	char* buf = (char*) commonBuffer;
	memset(buf, 0, BUF_SIZE_COMMON);
	while((size = file.readBytesUntil('\n', buf, BUF_SIZE_COMMON - 1)) > 0) {
		buf[size] = '\0';
		for(uint16_t i = 0; i < size; i++) {
			if(buf[i] < 32 || buf[i] > 126) {
				memset(buf+i, 0, size-i);
				debugD_P(PSTR("Found non-ascii, shortening line from %d to %d"), size, i);
				size = i;
				break;
			}
		}
		if(strncmp_P(buf, PSTR("boardType "), 10) == 0) {
			if(!lSys) { config.getSystemConfig(sys); lSys = true; };
			if(sys.boardType == 0xFF) {
				sys.boardType = String(buf+10).toInt();
			}
		} else if(strncmp_P(buf, PSTR("netmode "), 8) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			network.mode = String(buf+8).toInt();
		} else if(strncmp_P(buf, PSTR("ssid "), 5) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.ssid, buf+5, sizeof(network.ssid));
		} else if(strncmp_P(buf, PSTR("psk "), 4) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.psk, buf+4, sizeof(network.psk));
		} else if(strncmp_P(buf, PSTR("ip "), 3) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.ip, buf+3, sizeof(network.ip));
		} else if(strncmp_P(buf, PSTR("gateway "), 8) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.gateway, buf+8, sizeof(network.gateway));
		} else if(strncmp_P(buf, PSTR("subnet "), 7) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.subnet, buf+7, sizeof(network.subnet));
		} else if(strncmp_P(buf, PSTR("dns1 "), 5) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.dns1, buf+5, sizeof(network.dns1));
		} else if(strncmp_P(buf, PSTR("dns2 "), 5) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.dns2, buf+5, sizeof(network.dns2));
		} else if(strncmp_P(buf, PSTR("hostname "), 9) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			strlcpy(network.hostname, buf+9, sizeof(network.hostname));
		} else if(strncmp_P(buf, PSTR("use11b "), 7) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			network.use11b = String(buf+7).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("mdns "), 5) == 0) {
			if(!lNetwork) { config.getNetworkConfig(network); lNetwork = true; };
			network.mdns = String(buf+5).toInt() == 1;;
		#if defined(ESP32)
		} else if(strncmp_P(buf, PSTR("wgEnabled "), 10) == 0) {
			if(!lWireGuard) { config.getWireGuardConfig(wireGuard); lWireGuard = true; };
			wireGuard.enabled = String(buf+10).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("wgAddress "), 10) == 0) {
			if(!lWireGuard) { config.getWireGuardConfig(wireGuard); lWireGuard = true; };
			strncpy(wireGuard.address, buf+10, sizeof(wireGuard.address) - 1);
			wireGuard.address[sizeof(wireGuard.address) - 1] = 0;
		} else if(strncmp_P(buf, PSTR("wgPrivateKey "), 13) == 0) {
			if(!lWireGuard) { config.getWireGuardConfig(wireGuard); lWireGuard = true; };
			strncpy(wireGuard.privateKey, buf+13, sizeof(wireGuard.privateKey) - 1);
			wireGuard.privateKey[sizeof(wireGuard.privateKey) - 1] = 0;
		} else if(strncmp_P(buf, PSTR("wgPeerPublicKey "), 16) == 0) {
			if(!lWireGuard) { config.getWireGuardConfig(wireGuard); lWireGuard = true; };
			strncpy(wireGuard.peerPublicKey, buf+16, sizeof(wireGuard.peerPublicKey) - 1);
			wireGuard.peerPublicKey[sizeof(wireGuard.peerPublicKey) - 1] = 0;
		} else if(strncmp_P(buf, PSTR("wgEndpoint "), 11) == 0) {
			if(!lWireGuard) { config.getWireGuardConfig(wireGuard); lWireGuard = true; };
			strncpy(wireGuard.endpoint, buf+11, sizeof(wireGuard.endpoint) - 1);
			wireGuard.endpoint[sizeof(wireGuard.endpoint) - 1] = 0;
		} else if(strncmp_P(buf, PSTR("wgPort "), 7) == 0) {
			if(!lWireGuard) { config.getWireGuardConfig(wireGuard); lWireGuard = true; };
			long port = String(buf+7).toInt();
			if(port > 0 && port <= 65535) wireGuard.port = port;
		#endif
		} else if(strncmp_P(buf, PSTR("mqttHost "), 9) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			strlcpy(mqtt.host, buf+9, sizeof(mqtt.host));
		} else if(strncmp_P(buf, PSTR("mqttPort "), 9) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			mqtt.port = String(buf+9).toInt();
		} else if(strncmp_P(buf, PSTR("mqttClientId "), 13) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			strlcpy(mqtt.clientId, buf+13, sizeof(mqtt.clientId));
		} else if(strncmp_P(buf, PSTR("mqttPublishTopic "), 17) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			strlcpy(mqtt.publishTopic, buf+17, sizeof(mqtt.publishTopic));
		} else if(strncmp_P(buf, PSTR("mqttSubscribeTopic "), 19) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			strlcpy(mqtt.subscribeTopic, buf+19, sizeof(mqtt.subscribeTopic));
		} else if(strncmp_P(buf, PSTR("mqttUsername "), 13) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			strlcpy(mqtt.username, buf+13, sizeof(mqtt.username));
		} else if(strncmp_P(buf, PSTR("mqttPassword "), 13) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			strlcpy(mqtt.password, buf+13, sizeof(mqtt.password));
		} else if(strncmp_P(buf, PSTR("mqttPayloadFormat "), 18) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			mqtt.payloadFormat = String(buf+18).toInt();
		} else if(strncmp_P(buf, PSTR("mqttSsl "), 8) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			mqtt.ssl = String(buf+8).toInt() == 1;;
		} else if(strncmp_P(buf, PSTR("mqttTimeout "), 12) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			mqtt.timeout = String(buf+12).toInt();
		} else if(strncmp_P(buf, PSTR("mqttKeepalive "), 14) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			mqtt.keepalive = String(buf+14).toInt();
		} else if(strncmp_P(buf, PSTR("mqttRebootMinutes "), 18) == 0) {
			if(!lMqtt) { config.getMqttConfig(mqtt); lMqtt = true; };
			mqtt.rebootMinutes = String(buf+18).toInt();
		} else if(strncmp_P(buf, PSTR("webSecurity "), 12) == 0) {
			if(!lWeb) { config.getWebConfig(web); lWeb = true; };
			web.security = String(buf+12).toInt();
		} else if(strncmp_P(buf, PSTR("webUsername "), 12) == 0) {
			if(!lWeb) { config.getWebConfig(web); lWeb = true; };
			strlcpy(web.username, buf+12, sizeof(web.username));
		} else if(strncmp_P(buf, PSTR("webPassword "), 12) == 0) {
			if(!lWeb) { config.getWebConfig(web); lWeb = true; };
			strlcpy(web.password, buf+12, sizeof(web.password));
		} else if(strncmp_P(buf, PSTR("meterBaud "), 10) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.baud = String(buf+10).toInt();
		} else if(strncmp_P(buf, PSTR("meterParity "), 12) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.parity = 0;
			if(strncmp_P(buf+12, PSTR("7N1"), 3) == 0) meter.parity = 2;
			if(strncmp_P(buf+12, PSTR("8N1"), 3) == 0) meter.parity = 3;
			if(strncmp_P(buf+12, PSTR("8N2"), 3) == 0) meter.parity = 7;
			if(strncmp_P(buf+12, PSTR("7E1"), 3) == 0) meter.parity = 10;
			if(strncmp_P(buf+12, PSTR("8E1"), 3) == 0) meter.parity = 11;
		} else if(strncmp_P(buf, PSTR("meterInvert "), 12) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.invert = String(buf+12).toInt() == 1;;
		} else if(strncmp_P(buf, PSTR("meterDistributionSystem "), 24) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.distributionSystem = String(buf+24).toInt();
		} else if(strncmp_P(buf, PSTR("meterMainFuse "), 14) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.mainFuse = String(buf+14).toInt();
		} else if(strncmp_P(buf, PSTR("meterProductionCapacity "), 24) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.productionCapacity = String(buf+24).toInt();
		} else if(strncmp_P(buf, PSTR("meterEncryptionKey "), 19) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			if(size == 19 + sizeof(meter.encryptionKey) * 2) {
				fromHex(meter.encryptionKey, buf+19, sizeof(meter.encryptionKey));
			}
		} else if(strncmp_P(buf, PSTR("meterAuthenticationKey "), 23) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			if(size == 23 + sizeof(meter.authenticationKey) * 2) {
				fromHex(meter.authenticationKey, buf+23, sizeof(meter.authenticationKey));
			}
		} else if(strncmp_P(buf, PSTR("meterWattageMultiplier "), 23) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.wattageMultiplier = lround(String(buf+23).toDouble() * 1000.0);
		} else if(strncmp_P(buf, PSTR("meterVoltageMultiplier "), 23) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.voltageMultiplier = lround(String(buf+23).toDouble() * 1000.0);
		} else if(strncmp_P(buf, PSTR("meterAmperageMultiplier "), 24) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.amperageMultiplier = lround(String(buf+24).toDouble() * 1000.0);
		} else if(strncmp_P(buf, PSTR("meterAccumulatedMultiplier "), 27) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.accumulatedMultiplier = lround(String(buf+27).toDouble() * 1000.0);
		} else if(strncmp_P(buf, PSTR("gpioHanPin "), 11) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.rxPin = String(buf+11).toInt();
		} else if(strncmp_P(buf, PSTR("gpioHanPinPullup "), 17) == 0) {
			if(!lMeter) { config.getMeterConfig(meter); lMeter = true; };
			meter.rxPinPullup = String(buf+17).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("gpioApPin "), 10) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.apPin = String(buf+10).toInt();
		} else if(strncmp_P(buf, PSTR("gpioLedPin "), 11) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.ledPin = String(buf+11).toInt();
		} else if(strncmp_P(buf, PSTR("gpioLedInverted "), 16) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.ledInverted = String(buf+16).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("gpioLedPinRed "), 14) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.ledPinRed = String(buf+14).toInt();
		} else if(strncmp_P(buf, PSTR("gpioLedPinGreen "), 16) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.ledPinGreen = String(buf+16).toInt();
		} else if(strncmp_P(buf, PSTR("gpioLedPinBlue "), 15) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.ledPinBlue = String(buf+15).toInt();
		} else if(strncmp_P(buf, PSTR("gpioLedRgbInverted "), 19) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.ledRgbInverted = String(buf+19).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("gpioTempSensorPin "), 18) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.tempSensorPin = String(buf+18).toInt();
		} else if(strncmp_P(buf, PSTR("gpioTempAnalogSensorPin "), 24) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.tempAnalogSensorPin = String(buf+24).toInt();
		} else if(strncmp_P(buf, PSTR("gpioVccPin "), 11) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.vccPin = String(buf+11).toInt();
		} else if(strncmp_P(buf, PSTR("gpioVccOffset "), 14) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.vccOffset = lround(String(buf+14).toDouble() * 100.0);
		} else if(strncmp_P(buf, PSTR("gpioVccMultiplier "), 18) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.vccMultiplier = lround(String(buf+18).toDouble() * 1000.0);
		} else if(strncmp_P(buf, PSTR("gpioVccBootLimit "), 17) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.vccBootLimit = lround(String(buf+17).toDouble() * 10.0);
		} else if(strncmp_P(buf, PSTR("gpioVccResistorGnd "), 19) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.vccResistorGnd = String(buf+19).toInt();
		} else if(strncmp_P(buf, PSTR("gpioVccResistorVcc "), 19) == 0) {
			if(!lGpio) { config.getGpioConfig(gpio); lGpio = true; };
			gpio.vccResistorVcc = String(buf+19).toInt();
		} else if(strncmp_P(buf, PSTR("domoticzElidx "), 14) == 0) {
			if(!lDomo) { config.getDomoticzConfig(domo); lDomo = true; };
			domo.elidx = String(buf+14).toInt();
		} else if(strncmp_P(buf, PSTR("domoticzVl1idx "), 15) == 0) {
			if(!lDomo) { config.getDomoticzConfig(domo); lDomo = true; };
			domo.vl1idx = String(buf+15).toInt();
		} else if(strncmp_P(buf, PSTR("domoticzVl2idx "), 15) == 0) {
			if(!lDomo) { config.getDomoticzConfig(domo); lDomo = true; };
			domo.vl2idx = String(buf+15).toInt();
		} else if(strncmp_P(buf, PSTR("domoticzVl3idx "), 15) == 0) {
			if(!lDomo) { config.getDomoticzConfig(domo); lDomo = true; };
			domo.vl3idx = String(buf+15).toInt();
		} else if(strncmp_P(buf, PSTR("domoticzCl1idx "), 15) == 0) {
			if(!lDomo) { config.getDomoticzConfig(domo); lDomo = true; };
			domo.cl1idx = String(buf+15).toInt();
		} else if(strncmp_P(buf, PSTR("homeAssistantDiscoveryPrefix "), 29) == 0) {
			if(!lHa) { config.getHomeAssistantConfig(haconf); lHa = true; };
			strlcpy(haconf.discoveryPrefix, buf+29, sizeof(haconf.discoveryPrefix));
		} else if(strncmp_P(buf, PSTR("homeAssistantDiscoveryHostname "), 31) == 0) {
			if(!lHa) { config.getHomeAssistantConfig(haconf); lHa = true; };
			strlcpy(haconf.discoveryHostname, buf+31, sizeof(haconf.discoveryHostname));
		} else if(strncmp_P(buf, PSTR("homeAssistantDiscoveryNameTag "), 30) == 0) {
			if(!lHa) { config.getHomeAssistantConfig(haconf); lHa = true; };
			strlcpy(haconf.discoveryNameTag, buf+30, sizeof(haconf.discoveryNameTag));
		} else if(strncmp_P(buf, PSTR("ntpEnable "), 10) == 0) {
			if(!lNtp) { config.getNtpConfig(ntp); lNtp = true; };
			ntp.enable = String(buf+10).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("ntpServer "), 10) == 0) {
			if(!lNtp) { config.getNtpConfig(ntp); lNtp = true; };
			strlcpy(ntp.server, buf+10, sizeof(ntp.server));
		} else if(strncmp_P(buf, PSTR("ntpTimezone "), 12) == 0) {
			if(!lNtp) { config.getNtpConfig(ntp); lNtp = true; };
			strlcpy(ntp.timezone, buf+12, sizeof(ntp.timezone));
		} else if(strncmp_P(buf, PSTR("entsoeToken "), 12) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			strlcpy(price.entsoeToken, buf+12, sizeof(price.entsoeToken));
		} else if(strncmp_P(buf, PSTR("entsoeArea "), 11) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			strlcpy(price.area, buf+11, sizeof(price.area));
		} else if(strncmp_P(buf, PSTR("entsoeCurrency "), 15) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			strlcpy(price.currency, buf+15, sizeof(price.currency));
		} else if(strncmp_P(buf, PSTR("priceEnabled "), 13) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			price.enabled = String(buf+13).toInt() == 1;
		} else if(strncmp_P(buf, PSTR("priceEntsoeToken "), 17) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			strlcpy(price.entsoeToken, buf+17, sizeof(price.entsoeToken));
		} else if(strncmp_P(buf, PSTR("priceArea "), 10) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			strlcpy(price.area, buf+10, sizeof(price.area));
		} else if(strncmp_P(buf, PSTR("priceCurrency "), 14) == 0) {
			if(!lPrice) { config.getPriceServiceConfig(price); lPrice = true; };
			strlcpy(price.currency, buf+14, sizeof(price.currency));
		} else if(strncmp_P(buf, PSTR("priceModifier "), 14) == 0) {
			if(ps == NULL) ps = new PriceService(&Debug);
			PriceConfig pc;
			memset(&pc, 0, sizeof(PriceConfig));

			String line = String(buf+14);

			uint8_t priceIndex = line.substring(0, line.indexOf(" ")).toInt();
			if(priceIndex >= PRICE_CONFIG_MAX) {
				debugW_P(PSTR("Price modifier %d exceeds the maximum of %d"), priceIndex, PRICE_CONFIG_MAX);
				continue;
			}

			int nameStart = line.indexOf("\"");
			if(nameStart < 0) {
				debugW_P(PSTR("Price modifier without name start"));
				continue;
			}
			int nameEnd = line.indexOf("\"", nameStart+1);
			if(nameEnd < nameStart) {
				debugW_P(PSTR("Price modifier without name end"));
				continue;
			}
			String name = line.substring(nameStart+1, nameEnd);
			strlcpy(pc.name, name.c_str(), sizeof(pc.name));
			String rest = line.substring(nameEnd+1);

			String direction = getSplit(rest, 0);
			if(direction.equals("import")) {
				pc.direction = PRICE_DIRECTION_IMPORT;
			} else if(direction.equals("export")) {
				pc.direction = PRICE_DIRECTION_EXPORT;
			} else if(direction.equals("both")) {
				pc.direction = PRICE_DIRECTION_BOTH;
			} else {
				debugW_P(PSTR("Price modifier with unknown direction \"%s\""), direction.c_str());
				continue;
			}

			String type = getSplit(rest, 1);
			if(type.equals("fixed")) {
				pc.type = PRICE_TYPE_FIXED;
			} else if(type.equals("add")) {
				pc.type = PRICE_TYPE_ADD;
			} else if(type.equals("percent")) {
				pc.type = PRICE_TYPE_PCT;
			} else if(type.equals("subtract")) {
				pc.type = PRICE_TYPE_SUBTRACT;
			} else {
				debugW_P(PSTR("Price modifier unknown type"));
				continue;
			}

			pc.value = lround(getSplit(rest, 2).toDouble() * 10000.0);

			String days = getSplit(rest, 3);
			if(days.equals("all")) {
				pc.days = 0x7F;
			} else {
				pc.days = 0;
				if(days.indexOf("mo") >= 0) pc.days |= 1 << 0;
				if(days.indexOf("tu") >= 0) pc.days |= 1 << 1;
				if(days.indexOf("we") >= 0) pc.days |= 1 << 2;
				if(days.indexOf("th") >= 0) pc.days |= 1 << 3;
				if(days.indexOf("fr") >= 0) pc.days |= 1 << 4;
				if(days.indexOf("sa") >= 0) pc.days |= 1 << 5;
				if(days.indexOf("su") >= 0) pc.days |= 1 << 6;
			}

			String hours = getSplit(rest, 4);
			if(hours.equals("all")) {
				pc.hours = 0xFFFFFF;
			} else {
				pc.hours = 0;
				for(uint8_t i = 0; i < 24; i++) {
					char h[4];
					snprintf_P(h, 4, PSTR("%02d"), i);
					if(hours.indexOf(String(h)) >= 0) pc.hours |= 1 << i;
				}
			}

			String start = getSplit(rest, 5);
			pc.start_dayofmonth = start.substring(0, start.indexOf("-")).toInt();
			pc.start_month = start.substring(start.indexOf("-")+1).toInt();

			String end = getSplit(rest, 6);
			pc.end_dayofmonth = end.substring(0, end.indexOf("-")).toInt();
			pc.end_month = end.substring(end.indexOf("-")+1).toInt();

			ps->setPriceConfig(priceIndex, pc);
			priceModifierCount = priceIndex+1;
		} else if(strncmp_P(buf, PSTR("thresholds "), 11) == 0) {
			if(!lEac) { config.getEnergyAccountingConfig(eac); lEac = true; };
			int i = 0;
			char * pch = strtok (buf+11," ");
			while (pch != NULL && i < 10) {
				eac.thresholds[i++] = String(pch).toInt();
				pch = strtok (NULL, " ");
			}
			eac.hours = String(pch).toInt();
		} else if(strncmp_P(buf, PSTR("dayplot "), 8) == 0) {
			int i = 0;
			DayDataPoints day = { 0 };
			char * pch = strtok (buf+8," ");
			while (pch != NULL) {
				double val = String(pch).toDouble();
				if(day.version < 5) {
					if(i == 0) {
						day.version = val;
					} else if(i == 1) {
						day.lastMeterReadTime = val;
					} else if(i == 2) {
						day.activeImport = val;
					} else if(i > 2 && i < 27) {
						day.hImport[i-3] = val / 10;
					} else if(i == 27) {
						day.activeExport = val;
					} else if(i > 27 && i < 52) {
						day.hExport[i-28] = val / 10;
					}
				} else {
					if(i == 1) {
						day.lastMeterReadTime = val;
					} else if(i == 2) {
						day.activeImport = llround(day.version > 5 ? val * 1000 : val);
					} else if(i == 3) {
						day.accuracy = val;
					} else if(i > 3 && i < 28) {
						day.hImport[i-4] = val / pow(10, day.accuracy);
					} else if(i == 28) {
						day.activeExport = llround(day.version > 5 ? val * 1000 : val);
					} else if(i > 28 && i < 53) {
						day.hExport[i-29] = val / pow(10, day.accuracy);
					}
				}

				pch = strtok (NULL, " ");
				i++;
			}
			ds.setDayData(day);
			sDs = true;
		} else if(strncmp_P(buf, PSTR("monthplot "), 10) == 0) {
			int i = 0;
			MonthDataPoints month = { 0 };
			char * pch = strtok (buf+10," ");
			while (pch != NULL) {
				double val = String(pch).toDouble();
				if(month.version < 6) {
					if(i == 0) {
						month.version = val;
					} else if(i == 1) {
						month.lastMeterReadTime = val;
					} else if(i == 2) {
						month.activeImport = val;
					} else if(i > 2 && i < 34) {
						month.dImport[i-3] = val / 10;
					} else if(i == 34) {
						month.activeExport = val;
					} else if(i > 34 && i < 66) {
						month.dExport[i-35] = val / 10;
					}
				} else {
					if(i == 1) {
						month.lastMeterReadTime = val;
					} else if(i == 2) {
						month.activeImport = llround(month.version > 6 ? val * 1000 : val);
					} else if(i == 3) {
						month.accuracy = val;
					} else if(i > 3 && i < 35) {
						month.dImport[i-4] = val / pow(10, month.accuracy);
					} else if(i == 35) {
						month.activeExport = llround(month.version > 6 ? val * 1000 : val);
					} else if(i > 35 && i < 67) {
						month.dExport[i-36] = val / pow(10, month.accuracy);
					}
				}
				pch = strtok (NULL, " ");
				i++;
			}
			ds.setMonthData(month);
			sDs = true;
		} else if(strncmp_P(buf, PSTR("energyaccounting "), 17) == 0) {
			uint8_t i = 0;
			EnergyAccountingData ead = { 0, 0, 
                0, 0, 0, // Cost
                0, 0, 0, // Income
                0, 0, 0, // Last month import, export and accuracy
                0, 0, 0, // Peak 1
                0, 0, 0, // Peak 2
                0, 0, 0, // Peak 3
                0, 0, 0, // Peak 4
                0, 0, 0 // Peak 5
            };
			uint8_t peak = 0;
			uint64_t totalImport = 0, totalExport = 0;
			char * pch = strtok (buf+17," ");
			while (pch != NULL) {
				if(ead.version < 5) {
					if(i == 0) {
						long val = String(pch).toInt();
						ead.version = val;
					} else if(i == 1) {
						long val = String(pch).toInt();
						ead.month = val;
					} else if(i == 2) {
						float val = String(pch).toFloat();
						if(val > 0.0) {
							ead.peaks[0] = { 1, 0, (uint16_t) lround(val*100) };
						}
					} else if(i == 3) {
						float val = String(pch).toFloat();
						ead.costYesterday = lround(val * 100);
					} else if(i == 4) {
						float val = String(pch).toFloat();
						ead.costThisMonth = lround(val * 100);
					} else if(i == 5) {
						float val = String(pch).toFloat();
						ead.costLastMonth = lround(val * 100);
					} else if(i >= 6 && i < 18) {
						{			
							long val = String(pch).toInt();
							ead.peaks[peak].day = val;
						} 
						pch = strtok (NULL, " ");
						i++;
						{
							float val = String(pch).toFloat();
							ead.peaks[peak].value = lround(val * 100);
						}
						peak++;
					}
				} else if(ead.version < 7) {
					if(i == 1) {
						long val = String(pch).toInt();
						ead.month = val;
					} else if(i == 2) {
						float val = String(pch).toFloat();
						ead.costYesterday = lround(val * 100);
					} else if(i == 3) {
						float val = String(pch).toFloat();
						ead.costThisMonth = lround(val * 100);
					} else if(i == 4) {
						float val = String(pch).toFloat();
						ead.costLastMonth = lround(val * 100);
					} else if(i == 5) {
						float val = String(pch).toFloat();
						ead.incomeYesterday= lround(val * 100);
					} else if(i == 6) {
						float val = String(pch).toFloat();
						ead.incomeThisMonth = lround(val * 100);
					} else if(i == 7) {
						float val = String(pch).toFloat();
						ead.incomeLastMonth = lround(val * 100);
					} else if(i >= 8 && i < 18) {
						{			
							long val = String(pch).toInt();
							ead.peaks[peak].day = val;
						} 
						pch = strtok (NULL, " ");
						i++;
						{
							float val = String(pch).toFloat();
							ead.peaks[peak].value = lround(val * 100);
						}
						peak++;
					} else if(i == 18) {
						float val = String(pch).toFloat();
						totalImport = llround(val * 1000);
					} else if(i == 19) {
						float val = String(pch).toFloat();
						totalExport = llround(val * 1000);
					}
				} else {
					if(i == 1) {
						long val = String(pch).toInt();
						ead.month = val;
					} else if(i == 2) {
						float val = String(pch).toFloat();
						ead.costYesterday = lround(val * 100);
					} else if(i == 3) {
						float val = String(pch).toFloat();
						ead.costThisMonth = lround(val * 100);
					} else if(i == 4) {
						float val = String(pch).toFloat();
						ead.costLastMonth = lround(val * 100);
					} else if(i == 5) {
						float val = String(pch).toFloat();
						ead.incomeYesterday= lround(val * 100);
					} else if(i == 6) {
						float val = String(pch).toFloat();
						ead.incomeThisMonth = lround(val * 100);
					} else if(i == 7) {
						float val = String(pch).toFloat();
						ead.incomeLastMonth = lround(val * 100);
					} else if(i >= 8 && i < 23) {
						{			
							long val = String(pch).toInt();
							ead.peaks[peak].day = val;
						} 
						pch = strtok (NULL, " ");
						i++;
						{			
							long val = String(pch).toInt();
							ead.peaks[peak].hour = val;
						} 
						pch = strtok (NULL, " ");
						i++;
						{
							float val = String(pch).toFloat();
							ead.peaks[peak].value = lround(val * 100);
						}
						peak++;
					} else if(i == 23) {
						float val = String(pch).toFloat();
						totalImport = llround(val * 1000);
					} else if(i == 24) {
						float val = String(pch).toFloat();
						totalExport = llround(val * 1000);
					}
				}
				pch = strtok (NULL, " ");
				i++;
			}
            uint8_t accuracy = 0;
            uint64_t importUpdate = totalImport, exportUpdate = totalExport;
			while(importUpdate > UINT32_MAX || exportUpdate > UINT32_MAX) {
                accuracy++;
                importUpdate = totalImport / pow(10, accuracy);
                exportUpdate = totalExport / pow(10, accuracy);
            }
            ead.lastMonthImport = importUpdate;
            ead.lastMonthExport = exportUpdate;

			ead.version = 7;
			ea.setData(ead);
			sEa = true;
		}
		memset(buf, 0, 1024);
	}

	debugD_P(PSTR("Deleting config file"));
	file.close();
	if(!LittleFS.remove(FILE_CFG)) {
		debugW_P(PSTR("Unable to remove config file, formatting filesystem"));
		if(!sDs) {
			ds.load();
			sDs = true;
		}
		if(!sEa) {
			ea.load();
			sEa = true;
		}
		if(!LittleFS.format()) {
			debugE_P(PSTR("Unable to format broken filesystem"));
		}
	}

	debugI_P(PSTR("Saving configuration now..."));
	Serial.flush();
	if(lSys) config.setSystemConfig(sys);
	if(lNetwork) config.setNetworkConfig(network);
	if(lMqtt) config.setMqttConfig(mqtt);
	if(lWeb) config.setWebConfig(web);
	if(lMeter) config.setMeterConfig(meter);
	if(lGpio) config.setGpioConfig(gpio);
	if(lDomo) config.setDomoticzConfig(domo);
	if(lHa) config.setHomeAssistantConfig(haconf);
	if(lNtp) config.setNtpConfig(ntp);
	if(lPrice) config.setPriceServiceConfig(price);
	if(lEac) config.setEnergyAccountingConfig(eac);
	#if defined(ESP32)
	if(lWireGuard) config.setWireGuardConfig(wireGuard);
	#endif
	if(sDs) ds.save();
	if(sEa) ea.save();
	if(priceModifierCount > 0) ps->save();
	config.save();
	LittleFS.end();
}

void IRAM_ATTR onPulse() {
	pulses++;
}
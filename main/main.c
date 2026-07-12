#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/event_groups.h>

#include <esp_system.h>
#include <esp_event.h>
#include <esp_log.h>

#include <nvs_flash.h>

#include "B_SECRET.h"

#include "B_wifi.h"
#include "B_time.h"
#include "B_mqtt.h"
#include "B_alarm.h"
#include "B_tcpServer.h"
#include "B_deviceAdmin.h"
#include "B_ledController.h"
#include "B_BarnaNetCommand.h"

#define B_BUILTIN_LED 2

static const char *tag = "LedController";

B_addressMap_t addressMap = { 0 };

struct B_TCPIngressTaskParameter tcpIngressTaskParameter = { 0 };
struct B_AlarmTaskParameter alarmTaskParameter = { 0 };
struct B_MQTTTaskParameter mqttTaskParameter = { 0 };
struct B_DeviceAdminTaskParameter deviceAdminTaskParameter = { 0 };
struct B_LedControllerTaskParameter ledControllerTaskParameter = { 0 };

extern const uint8_t azureRootCert_start[]		asm("_binary_DigiCertGlobalRootG2_crt_pem_start");
extern const uint8_t azureRootCert_end[]		asm("_binary_DigiCertGlobalRootG2_crt_pem_end");

extern const uint8_t azureIotClientCert_start[]	asm("_binary_" CONFIG_B_MQTT_DEVICE_ID "_crt_start");
extern const uint8_t azureIotClientCert_end[]	asm("_binary_" CONFIG_B_MQTT_DEVICE_ID "_crt_end");

extern const uint8_t azureIotClientKey_start[]	asm("_binary_" CONFIG_B_MQTT_DEVICE_ID "_key_start");
extern const uint8_t azureIotClientKey_end[]		asm("_binary_" CONFIG_B_MQTT_DEVICE_ID "_key_end");

void IoTTwinSynchronizationCallback(const char* json, size_t len)
{
	ESP_LOGI(tag, "IoT Twin Synchronization Callback called with payload: %.*s", len, json);
}

void IoTTwinDesiredStateCallback(const char* json, size_t len)
{
	ESP_LOGI(tag, "IoT Twin Desired State Callback called with payload: %.*s", len, json);
}

B_twinEvent_t IoTTwinReportedStateCallback()
{
	ESP_LOGI(tag, "IoT Twin Reported State Callback called");

	B_twinEvent_t event = { 0 };
	const char* reportedState = "{\"reportedProperty\": \"reportedValue\"}";

	event.payload = malloc(strlen(reportedState) + 1);
	if (event.payload == NULL) {
		ESP_LOGE(tag, "Failed to allocate memory for reported state payload");
		return event;
	}

	strcpy(event.payload, reportedState);
	event.payloadLen = strlen(reportedState);

	return event;
}

void app_main()
{
	// Init NVS
	esp_err_t flashReturn = nvs_flash_init();
	if (flashReturn == ESP_ERR_NVS_NO_FREE_PAGES || flashReturn == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		// NVS partition was truncated and needs to be erased
		ESP_ERROR_CHECK(nvs_flash_erase());
		ESP_LOGI(tag, "NVS partition got corrupted, erased it");
		flashReturn = nvs_flash_init();
	}
	ESP_ERROR_CHECK(flashReturn);

	// Set up boot light
	ESP_ERROR_CHECK(gpio_reset_pin(B_BUILTIN_LED));
	ESP_ERROR_CHECK(gpio_set_direction(B_BUILTIN_LED, GPIO_MODE_DEF_OUTPUT));
	ESP_ERROR_CHECK(gpio_set_level(B_BUILTIN_LED, 1));
	ESP_LOGI(tag, "GPIO is on for pin: %i", B_BUILTIN_LED);

	// Connect to WIFI
	if (B_WifiConnect(B_AP_SSID, B_AP_PASS) != B_WIFI_OK) {
		ESP_LOGE(tag, "Wifi failed");
		return;
	}

	// NTP
	if (!B_SyncTime()){
		ESP_LOGE(tag, "Failed to get time");
		// Not restarting device, because it may get into a loop
		//esp_restart();
		return;
	}
	B_PrintLocalTime();

	// Address Map
	if (!B_AddressMapInit(&addressMap, 5)) {
		ESP_LOGE(tag, "Failed to create address map");
		B_SntpCleanup();
		return;
	}

	// Create command queues (maximum 10 commands)
	QueueHandle_t tcpCommandQueue = xQueueCreate(10, sizeof(B_command_t));
	QueueHandle_t alarmCommandQueue = xQueueCreate(10, sizeof(B_command_t));
	QueueHandle_t mqttCommandQueue = xQueueCreate(10, sizeof(B_command_t));
	QueueHandle_t deviceAdminCommandQueue = xQueueCreate(10, sizeof(B_command_t));
	QueueHandle_t ledCommandQueue = xQueueCreate(10, sizeof(B_command_t));
	if (tcpCommandQueue == NULL || alarmCommandQueue == NULL || mqttCommandQueue == NULL || deviceAdminCommandQueue == NULL || ledCommandQueue == NULL) {
		ESP_LOGE(tag, "Failed to create queues");
		B_SntpCleanup();
		B_AddressmapCleanup(&addressMap);
		return;
	}
	
	// Prepare TCP task parameters
	tcpIngressTaskParameter.addressMap = &addressMap;

	// Prepare MQTT task parameters
	mqttTaskParameter.addressMap = &addressMap;
	mqttTaskParameter.verificationCertificate = (const char*)azureRootCert_start;
	mqttTaskParameter.authenticationCertificate = (const char*)azureIotClientCert_start;
	mqttTaskParameter.authenticationKey = (const char*)azureIotClientKey_start;
	mqttTaskParameter.twinTaskStackSize = 1024 * 3;
	mqttTaskParameter.SynchronizationCallback = IoTTwinSynchronizationCallback;
	mqttTaskParameter.DesiredStateCallback = IoTTwinDesiredStateCallback;
	mqttTaskParameter.ReportedStateCallback = IoTTwinReportedStateCallback;

	// Prepare alarm task parameters
	alarmTaskParameter.addressMap = &addressMap;

	// Prepare device admin task parameters
	deviceAdminTaskParameter.addressMap = &addressMap;

	// Prepare led task parameters
	ledControllerTaskParameter.addressMap = &addressMap;

	// Insert queues into the address map
	B_InsertAddress(&addressMap, 0, B_TASKID_TCP, tcpCommandQueue, B_TASK_FLAG_ONLY_REPLY);
	B_InsertAddress(&addressMap, 1, B_TASKID_ALARM, alarmCommandQueue, B_TASK_FLAG_NO_REPLY);
	B_InsertAddress(&addressMap, 2, B_TASKID_MQTT, mqttCommandQueue, 0);
	B_InsertAddress(&addressMap, 3, B_TASKID_DEVICEADMIN, deviceAdminCommandQueue, 0);
	B_InsertAddress(&addressMap, 4, B_TASKID_LED, ledCommandQueue, 0);

	// Create and start tasks
	xTaskCreate(B_TCPIngressTask, "B_TCPIngressTask", 1024 * 4, &tcpIngressTaskParameter, 3, NULL);
	xTaskCreate(B_AlarmTask, "B_AlarmTask", 1024 * 3, &alarmTaskParameter, 3, NULL);
	xTaskCreate(B_LedControllerTask, "B_LedControllerTask", 1024 * 4, &ledControllerTaskParameter, 3, NULL);
	xTaskCreate(B_DeviceAdminTask, "B_DeviceAdminTask", 1024 * 3, &deviceAdminTaskParameter, 3, NULL);
	xTaskCreate(B_MQTTTask, "B_MQTTTask", 1024 * 4, &mqttTaskParameter, 3, NULL);

	// Turn off boot light
	ESP_ERROR_CHECK(gpio_set_level(B_BUILTIN_LED, 0));

	// A task should never return (when should the systems be cleaned up?)
	// app_main can return in ESP IDF (https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/startup.html#application-startup)
	//vTaskDelete(NULL);

	//B_SntpCleanup();
	//B_WifiDisconnect();
	//B_WifiCleanup();
	//B_AddressmapCleanup(&addressMap);
}

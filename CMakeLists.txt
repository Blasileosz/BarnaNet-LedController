cmake_minimum_required(VERSION 3.16.0)
set(ENV{IDF_TARGET} esp32)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(BarnaNet-LedController)

# https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-guides/build-system.html#embedding-binary-data
# https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/build-system.html#adding-conditional-configuration
# EMBED_TXTFILES only embeds to the component
# target_add_binary_data adds the files to the whole project
if (DEFINED CONFIG_B_MQTT_DEVICE_ID)
	message(STATUS "MQTT device ID: ${CONFIG_B_MQTT_DEVICE_ID}")

	target_add_binary_data(${CMAKE_PROJECT_NAME}.elf "./certs/DigiCertGlobalRootG2.crt.pem" TEXT)
	target_add_binary_data(${CMAKE_PROJECT_NAME}.elf "./certs/${CONFIG_B_MQTT_DEVICE_ID}.crt" TEXT)
	target_add_binary_data(${CMAKE_PROJECT_NAME}.elf "./certs/${CONFIG_B_MQTT_DEVICE_ID}.key" TEXT)
endif()

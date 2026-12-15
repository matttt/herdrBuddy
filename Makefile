PIO_HOME ?= $(HOME)/.platformio
PIO := $(PIO_HOME)/penv/bin/platformio
PYTHON := $(PIO_HOME)/penv/bin/python3
BUILD := .pio/build/waveshare_esp32_s3_touch_lcd_4_3
IMAGE := dist/herdr-buddy-4.3.bin

.PHONY: build upload bridge package test mac-zip

build:
	"$(PIO)" run

mac-zip:
	"$(PYTHON)" mac/package.py

upload:
	"$(PIO)" run -t upload $(if $(PORT),--upload-port "$(PORT)")

bridge:
	./Herdr\ Buddy.command $(if $(PORT),--port "$(PORT)")

package: build
	grep -qF 'src/esp_lcd_rgb_driver.c.o' "$(BUILD)/firmware.map"
	! grep -qF 'libesp_lcd.a(esp_lcd_panel_rgb.c.obj)' "$(BUILD)/firmware.map"
	mkdir -p dist
	"$(PIO_HOME)/penv/bin/esptool" --chip esp32s3 merge-bin -o "$(IMAGE)" \
	    0x0 "$(BUILD)/bootloader.bin" 0x8000 "$(BUILD)/partitions.bin" \
	    0xe000 "$(PIO_HOME)/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin" \
	    0x10000 "$(BUILD)/firmware.bin"

test: build
	"$(PYTHON)" -m unittest discover -s tests -v
	cmake -S tests -B .build
	cmake --build .build --target buddy_test -j 8
	./Herdr\ Buddy.command --demo --check | .build/buddy_test preview.png

# TonyOS — simulator shortcuts (+ flashing the board)
BUILD_DIR := build

.PHONY: sim build run clean shots flash monitor ota ota-release

sim: build run

build:
	cmake -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=Debug
	cmake --build $(BUILD_DIR) -j

run:
	./$(BUILD_DIR)/tonyos_sim

clean:
	rm -rf $(BUILD_DIR)

# Save a screenshot of each main screen to shots/
shots: build
	rm -rf shots && mkdir -p shots
	mkdir -p shots/sd
	TONYOS_SHOTS=shots TONYOS_SD=shots/sd ./$(BUILD_DIR)/tonyos_sim
	cd shots && rm -rf sd && for f in *.ppm; do sips -s format png "$$f" --out "$${f%.ppm}.png" >/dev/null && rm "$$f"; done

# Board: build, flash over USB and show the boot log (tools/flash.sh --help for options)
flash:
	tools/flash.sh

monitor:
	pio device monitor -e board

# Over Wi-Fi to a running board (TONYOS_TOKEN from Settings > Network > Web panel)
ota:
	@test -n "$$TONYOS_TOKEN" || (echo "Set TONYOS_TOKEN to the API token shown in Settings > Network > Web panel" && exit 1)
	TONYOS_HOST=$${TONYOS_HOST:-tonyos.local} pio run -e ota -t upload

# Publish an update for the boards: build, then write ota/ (commit and push it)
ota-release:
	pio run -e board
	python3 tools/make_ota.py --notes "$(NOTES)"

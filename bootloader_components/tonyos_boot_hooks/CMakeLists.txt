# Bootloader hook: turns the backlight off the moment the bootloader starts.
# Only a USB flash updates the bootloader (OTA updates don't touch it).
idf_component_register(SRCS "hooks.c"
                       PRIV_REQUIRES soc esp_rom)

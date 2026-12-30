#pragma once

#define OS_NAME     "TonyOS"
#define OS_VERSION  "0.1.15"

// Updates: the ota/ota.json manifest in this repo (see tools/make_ota.py). Read
// through the GitHub API; a private repo also needs a read-only token (set in
// the web panel). Settings key ota_url overrides it.
#define UPDATE_REPO "Tony-Emad/TonyOS"
#define OTA_MANIFEST "ota/ota.json"
#define OTA_BRANCH "main"

// Network name: http://tonyos.local (mDNS) and the DHCP host name
#define HOSTNAME    "tonyos"

#define SCREEN_W    480
#define SCREEN_H    480

// Flash layout (16 MB): bootloader + 2 OTA app slots + LittleFS data partition
#define DATA_PARTITION_SIZE  (7u * 1024 * 1024)

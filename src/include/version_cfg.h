#pragma once

#include "../common/comm_cfg.h"

#define APP_RELEASE 0x10
#define APP_BUILD 0x01
#define STACK_RELEASE 0x30
#define STACK_BUILD 0x01
#define MANUFACTURER_CODE_TELINK 0x1141
#if RTC_BOARD == 1
#define IMAGE_TYPE 0xF341
#elif RTC_BOARD == 2
#define IMAGE_TYPE 0xF342
#else
#error RTC_BOARD must be 1 or 2
#endif
#define FILE_VERSION ((APP_RELEASE << 24) | (APP_BUILD << 16) | (STACK_RELEASE << 8) | STACK_BUILD)

#define IS_BOOT_LOADER_IMAGE 0
#define RESV_FOR_APP_RAM_CODE_SIZE 0
#define IMAGE_OFFSET APP_IMAGE_ADDR


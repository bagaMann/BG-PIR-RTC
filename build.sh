#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
root=$PWD
board=${1:-all}
if [[ "$board" == all ]]; then
    bash "$root/build.sh" 1
    bash "$root/build.sh" 2
    exit
fi
[[ "$board" == 1 || "$board" == 2 ]] || { echo "Usage: ./build.sh [1|2|all]"; exit 2; }
name=BG-PIR-RTC-V$board
export RTC_BOARD=$board
upstream=https://github.com/slacky1965/ts0201_tz3000_zed.git
revision=9c2f404cebf4ee6f5771bb4de4fef6de89f872a7
tc32=${COMPILE_PREFIX:-/opt/tc32/bin/tc32}
cache=$root/.build/upstream.git

if ! command -v "${tc32}-elf-gcc" >/dev/null; then
    printf 'TC32 compiler not found: %s-elf-gcc\n' "$tc32" >&2
    exit 1
fi

mkdir -p "$root/.build"
if [[ ! -d "$cache" ]]; then
    git init --quiet --bare "$cache"
fi
if ! git --git-dir="$cache" cat-file -e "$revision^{commit}" 2>/dev/null; then
    git --git-dir="$cache" fetch --depth=1 "$upstream" "$revision"
fi

stage=$(mktemp -d "$root/.build/compile.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
git --git-dir="$cache" archive "$revision" makefile make tl_zigbee_sdk tools \
    src/common/comm_cfg.h src/include/stack_cfg.h | tar -xf - -C "$stage"
cp -a "$root/src/." "$stage/src/"
cp "$root/project.mk" "$stage/"
sed -i -E 's/^(#define[[:space:]]+ZCL_CLUSTER_NUM_MAX)[[:space:]]+[0-9]+/\1 24/;s/^(#define[[:space:]]+ZCL_REPORTING_TABLE_NUM)[[:space:]]+[0-9]+/\1 24/' "$stage/src/include/stack_cfg.h"
cd "$stage"
mkdir -p bin

# Generate only the native $name OTA image. Drop the vendor cross-flash image.
sed -i '/Create zigbee Tuya OTA file/d; /-m $(MANUF_CODE)/d; /-$(RM).*ts0201.*\.zigbee/d; s/Slacky-DIY OTA/BG-PIR-RTC OTA/; /\(^ZCL_VERSION_FILE :=\)/c\ZCL_VERSION_FILE :=' makefile
# Remove the thermostat-only debug hooks from the vendor BDB source.
sed -i '/^[[:space:]]*#include "app_utility.h"/d; /APP_DEBUG(DEBUG_BIND_EN,/d' tl_zigbee_sdk/zigbee/bdb/bdb.c
# Keep upstream startup/retention/flash voltage protection. Reuse its fresh
# voltage reading for the light divider without updating battery attributes.
python3 - <<'PYBAT'
from pathlib import Path
p = Path("tl_zigbee_sdk/proj/drivers/drv_hw.c")
s = p.read_text()
a = s.index("void voltage_detect(bool powerOn)")
b = s.index("\n}\n#endif", a)
s = s[:b] + "\n    extern void bg_battery_voltage_sampled(u16 mv);\n    bg_battery_voltage_sampled(voltage);" + s[b:]
p.write_text(s)
PYBAT
# Reserve the last 256 bytes of SRAM for SWire. Stack starts below the mailbox.
sws_address=00847f00
link=tl_zigbee_sdk/platform/boot/8258/boot_8258.link
sed -i "s/PROVIDE(_stack_end_ = 0x850000);/PROVIDE(_stack_end_ = 0x$sws_address);/" "$link"
sed -i "\$i\    .sws_mailbox 0x$sws_address (NOLOAD) : { KEEP(*(.sws_mailbox)) }\n    ASSERT(SIZEOF(.sws_mailbox) == 0x100, \"Unexpected SWS mailbox size\")" "$link"
# SWS formatting is independent of the disabled UART/USB transport.
python3 - <<'PYPM'
from pathlib import Path
p = Path("tl_zigbee_sdk/proj/common/tlPrintf.h")
s = p.read_text()
assert s.count("#if (UART_PRINTF_MODE || USB_PRINTF_MODE)") == 1
p.write_text(s.replace("#if (UART_PRINTF_MODE || USB_PRINTF_MODE)",
                       "#if (UART_PRINTF_MODE || USB_PRINTF_MODE || BG_SWS_PRINTF)"))
p = Path("tl_zigbee_sdk/platform/services/b85m/irq_handler.c")
s = p.read_text()
for call in ("drv_uart_rx_irq_handler();", "drv_uart_tx_irq_handler();"):
    assert s.count(call) == 2
    s = s.replace(call, "\n#if MODULE_UART_ENABLE\n        " + call + "\n#endif\n")
p.write_text(s)
p = Path("tl_zigbee_sdk/proj/drivers/drv_pm.c")
s = p.read_text()
needle = "    cpu_sleep_wakeup(sleep_mode, srcType, clock_time() + durationMs * 1000 * S_TIMER_CLOCK_1US);"
assert s.count(needle) == 1
s = s.replace(needle, "    extern volatile int bg_pm_hw_status;\n" +
              needle.replace("cpu_sleep_wakeup(", "bg_pm_hw_status = cpu_sleep_wakeup("))
p.write_text(s)
PYPM
# The application schedules illuminance reports using the SDK configuration table.
python3 - <<'PYSDK'
from pathlib import Path

source = Path("tl_zigbee_sdk/zigbee/zcl/zcl_reporting.c")
code = source.read_text()
condition = "pEntry->used && (pEntry->maxInterval != 0xFFFF) &&"
assert code.count(condition) == 3
code = code.replace(condition, condition + """
                !((pEntry->clusterID == ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT ||
                   pEntry->clusterID == ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT ||
                   pEntry->clusterID == ZCL_CLUSTER_MS_RELATIVE_HUMIDITY) &&
                  pEntry->attrID == ZCL_ATTRID_MEASURED_VALUE) &&""")
source.write_text(code)
PYSDK
# Validate PIR and light settings before SDK writes, including Write Undivided.
python3 - <<'PYSDK'
from pathlib import Path

source = Path("tl_zigbee_sdk/zigbee/zcl/zcl.c")
code = source.read_text()
include = '#include "zcl_include.h"'
assert code.count(include) == 1
code = code.replace(include, include + '\n#include "bg_pir.h"')
start = code.index("_CODE_ZCL_ status_t zcl_attrWrite(")
needle = "    if (enable) {"
offset = code.index(needle, start)
code = code[:offset] + """    extern bool rtc_check_write(u8, u16, zclWriteRec_t *, u8, bool);
    if (!rtc_check_write(endpoint, clusterId, pWriteRec, 1, FALSE))
        return ZCL_STA_INVALID_VALUE;
    if (clusterId == ZCL_CLUSTER_MS_OCCUPANCY_SENSING) {
        switch (pWriteRec->attrID) {
        case 0x0010:
        case 0x0011:
            if (pWriteRec->attrData[0] == 0xff && pWriteRec->attrData[1] == 0xff)
                return ZCL_STA_INVALID_VALUE;
            break;
        case BG_ATTR_ENABLE_OCCUPIED:
        case BG_ATTR_ENABLE_UNOCCUPIED:
        case BG_ATTR_OCCUPANCY_CONTROL:
        case BG_ATTR_SCENE_ON:
            if (pWriteRec->attrData[0] > 1)
                return ZCL_STA_INVALID_VALUE;
            break;
        case 0x0012:
            if (!pWriteRec->attrData[0] || pWriteRec->attrData[0] == 0xff)
                return ZCL_STA_INVALID_VALUE;
            break;
        }
    }

    if (clusterId == ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT) {
        switch (pWriteRec->attrID) {
        case BG_ATTR_MIN_MEASURED:
        case BG_ATTR_MAX_MEASURED:
            if (BUILD_U16(pWriteRec->attrData[0], pWriteRec->attrData[1]) == 0xffff)
                return ZCL_STA_INVALID_VALUE;
            break;
        case BG_ATTR_MEASURED_CONTROL:
            if (pWriteRec->attrData[0] > 1)
                return ZCL_STA_INVALID_VALUE;
            break;
        }
    }

""" + code[offset:]

# Ordinary writes validate each pair in order. An undivided write validates the
# resulting pair before applying any record, regardless of record order.
ordinary = "        status = zcl_attrWrite(endpoint, clusterId, pWriteRec, TRUE);"
assert code.count(ordinary) == 1
code = code.replace(ordinary, """        status = zcl_attrWrite(endpoint, clusterId, pWriteRec, FALSE);
        if (status == ZCL_STA_SUCCESS && clusterId == ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT &&
            (pWriteRec->attrID == BG_ATTR_MIN_MEASURED || pWriteRec->attrID == BG_ATTR_MAX_MEASURED)) {
            u16 value = BUILD_U16(pWriteRec->attrData[0], pWriteRec->attrData[1]);
            if (pWriteRec->attrID == BG_ATTR_MIN_MEASURED ?
                    value >= bg_lux_config.max_lux : value <= bg_lux_config.min_lux)
                status = ZCL_STA_INVALID_VALUE;
        }
        extern bool rtc_check_write(u8, u16, zclWriteRec_t *, u8, bool);
        if (status == ZCL_STA_SUCCESS && !rtc_check_write(endpoint, clusterId, pWriteRec, 1, TRUE))
            status = ZCL_STA_INVALID_VALUE;
        if (status == ZCL_STA_SUCCESS)
            status = zcl_attrWrite(endpoint, clusterId, pWriteRec, TRUE);""")
undivided = "    pWriteRspCmd->numAttr = pWriteCmd->numAttr;\n\n    if (needWrite) {"
assert code.count(undivided) == 1
code = code.replace(undivided, """    extern bool rtc_check_write(u8, u16, zclWriteRec_t *, u8, bool);
    if (needWrite && !rtc_check_write(endpoint, clusterId, pWriteCmd->attrList, pWriteCmd->numAttr, TRUE)) {
        needWrite = FALSE;
        for (u8 i = 0; i < pWriteCmd->numAttr; ++i)
            pWriteRspCmd->attrList[i].status = ZCL_STA_INVALID_VALUE;
    }
    if (needWrite && clusterId == ZCL_CLUSTER_MS_ILLUMINANCE_MEASUREMENT) {
        u16 minLux = bg_lux_config.min_lux;
        u16 maxLux = bg_lux_config.max_lux;
        for (u8 i = 0; i < pWriteCmd->numAttr; i++) {
            pWriteRec = &pWriteCmd->attrList[i];
            if (pWriteRec->attrID == BG_ATTR_MIN_MEASURED)
                minLux = BUILD_U16(pWriteRec->attrData[0], pWriteRec->attrData[1]);
            if (pWriteRec->attrID == BG_ATTR_MAX_MEASURED)
                maxLux = BUILD_U16(pWriteRec->attrData[0], pWriteRec->attrData[1]);
        }
        if (minLux >= maxLux) {
            needWrite = FALSE;
            for (u8 i = 0; i < pWriteCmd->numAttr; i++) {
                u16 id = pWriteCmd->attrList[i].attrID;
                if (id == BG_ATTR_MIN_MEASURED || id == BG_ATTR_MAX_MEASURED)
                    pWriteRspCmd->attrList[i].status = ZCL_STA_INVALID_VALUE;
            }
        }
    }

""" + undivided)
source.write_text(code)
PYSDK
options=(PROJECT_NAME=$name PROJECT_DEF=-DRTC_BOARD=$board DEBUG=-DUART_PRINTF_MODE=0 "COMPILE_PREFIX=$tc32")
make "${options[@]}" pre-build
make "${options[@]}" -j2 out/$name.bin

ota=(bin/*-$name.zigbee)
python3 - out/$name.bin "${ota[@]}" <<'PY'
import os
import binascii
import struct
import sys
from pathlib import Path

binary, ota = (Path(path).read_bytes() for path in sys.argv[1:])
assert len(binary) <= 0x36000, 'Firmware exceeds the Telink OTA image limit'
assert binary[6:8] == b'\x5d\x02'
assert struct.unpack_from('<I', binary, 8)[0] == 0x544C4E4B
assert struct.unpack_from('<I', binary, 24)[0] == len(binary)
assert struct.unpack_from('<I', binary, len(binary) - 4)[0] == (binascii.crc32(binary[:-4]) ^ 0xffffffff)
assert struct.unpack_from('<I', ota)[0] == 0x0BEEF11E
assert struct.unpack_from('<H', ota, 6)[0] == 56
assert ota[10:14] == binary[18:22] and ota[14:18] == binary[2:6]
assert struct.unpack_from('<I', ota, 52)[0] == len(ota)
assert struct.unpack_from('<HI', ota, 56) == (0, len(binary))
assert ota[62:] == binary
assert struct.unpack_from('<HHI',ota,10)==(0x1141,0xF340+int(os.environ["RTC_BOARD"]),0x10013001)
PY

sws=$("${tc32}-elf-nm" out/$name.elf | awk '$3 == "bg_sws_mailbox" {print "0x" $1}')
[[ "$sws" == "0x$sws_address" ]]
mkdir -p "$root/bin"
cp out/$name.bin "${ota[@]}" "$root/bin/"
cp out/$name.elf "$root/bin/"
"${tc32}-elf-nm" -n out/$name.elf > "$root/bin/$name-symbols.txt"
"${tc32}-elf-size" -A out/$name.elf > "$root/bin/$name-sections.txt"
python3 - "$root/bin/$name-symbols.txt" <<'PYRAM'
from pathlib import Path
import sys
symbols = {r.split()[2]: int(r.split()[0], 16) for r in Path(sys.argv[1]).read_text().splitlines() if len(r.split()) == 3}
assert symbols['_stack_end_'] == 0x847f00
assert symbols['_end_bss_'] + 0x800 < 0x847f00, 'Insufficient retained stack'
assert symbols['bg_sws_mailbox'] == 0x847f00
for symbol in ('uart_init_baudrate', 'uart_ndma_send_byte', 'soft_uart_putc', 'drv_console_init', 'drv_uart_rx_irq_handler', 'drv_uart_tx_irq_handler', 'uart_dma_send'):
    assert symbol not in symbols, 'UART linked: ' + symbol
print('Retained RAM/stack/mailbox and absence of UART code verified')
PYRAM
printf 'SWS address: %s\n' "$sws"
printf '%s\n' "$sws" > "$root/bin/SWS_ADDRESS.txt"
printf "Images: %s/bin/$name.bin and %s/%s\n" "$root" "$root" "${ota[0]}"


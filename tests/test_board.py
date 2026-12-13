"""Supply WHT20 wire frames to the GPIO-level driver for each board."""
from pathlib import Path
import tempfile
import subprocess
ROOT=Path(__file__).resolve().parents[1]
stub=r'''
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
typedef int32_t s32;
typedef int GPIO_PinTypeDef;
#define RADAR_SCL 1
#define RADAR_SDA 2
#define PIR_PIN 3
#define GPIO_PC3 4
#define GPIO_PC4 5
#define GPIO_PC5 6
#define PM_PIN_PULLUP_10K 3
static u8 wire[7]={0x18,0x80,0x00,0x06,0x00,0x00,0};
static int pos=-1;
static bool reading;
static int gpio_read(int pin){
    if (pin!=GPIO_PC3 || !reading || pos++<0) return 0;
    int bit=pos-1;
    assert(bit<56);
    return (wire[bit/8]>>(7-bit%8))&1;
}
#define sleep_us(n) ((void)0)
static void gpio_set_output_en(int pin,int en){(void)pin;(void)en;}
#define gpio_setup_up_down_resistor(a,b) ((void)0)
'''
test=r'''
#include "board.c"
int main(void){
    s16 t; u16 h;
    board_init();assert(wht_trigger());
    reading=true;
    assert(wht_read(&t,&h));
    assert(t==2500 && h==5000);
    pos=-1;wire[1]^=1;assert(!wht_read(&t,&h));
    pos=-1;reading=false;assert(wht_trigger());reading=true;
    wire[1]^=1;wire[0]|=0x80;
    assert(!wht_read(&t,&h));
}
'''
crc=255
for byte in [24,128,0,6,0,0]:
    crc^=byte
    for _ in range(8):
        crc=((crc<<1) ^ (0x31 if crc & 128 else 0)) & 255
stub=stub.replace('0x06,0x00,0x00,0}',f'0x06,0x00,0x00,{crc}}}')
with tempfile.TemporaryDirectory() as d:
    d=Path(d)
    (d/'zb_common.h').write_text(stub)
    (d/'test.c').write_text(test)
    for board in (1,2):
        subprocess.run(['cc','-std=c11','-Wall','-Werror',f'-DRTC_BOARD={board}',f'-I{d}',f'-I{ROOT/"src"}',f'-I{ROOT/"src/include"}',str(d/'test.c'),'-o',str(d/'test')],check=True)
        subprocess.run([str(d/'test')],check=True)
print('PASS WHT20: 25.0 C, 50.0 %RH, CRC failure and busy rejection')

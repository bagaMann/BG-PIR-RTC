#!/usr/bin/env python3
"""Run actual log.c with a simulated pvvx TLSRPGM mailbox reader."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUB = r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define CLOCK_16M_SYS_TIMER_CLK_1MS 16000u
static u32 tick;
static unsigned stats_calls;
void bg_pm_log_stats(void){++stats_calls;}
static u32 clock_time(void){return tick;}
static bool clock_time_exceed(u32 start,u32 us){return tick-start>us*16u;}
'''
CHECKS = r'''
static char console[4096];
static unsigned console_length, reader_capacity=253;
static void line(const char *s){while(*s)drv_putchar(*s++);}
static void poll(void){for(unsigned i=0;i<2048;i++)bg_log_poll();}
static void advance(unsigned us){tick+=us*16u;poll();}
/* Test readers with both 253- and 254-byte capacities. A length of 254
 * cannot be treated as a universal control command. */
static void reader(void){
    assert(bg_sws_mailbox.id==0x55);
    unsigned n=bg_sws_mailbox.len;
    if(n && n<=reader_capacity){
        assert(n<=253); /* Firmware must never ask to read the stale tail. */
        assert(console_length+n<sizeof(console));
        memcpy(console+console_length,(const void*)bg_sws_mailbox.data,n);
        console_length+=n;console[console_length]=0;
    }
    if(n)bg_sws_mailbox.len=0;
}
int main(void){
    tick=0xff000000;bg_log_init();
    line("[BOOT] test\r\n");poll();
    assert(bg_log_busy() && bg_sws_mailbox.len>0);
    advance(30001);
    assert(bg_sws_mailbox.len==255 && !bg_log_busy());
    /* The reader reopens the closed mailbox. An empty session stays awake. */
    reader();poll();assert(bg_log_busy());
    if(bg_sws_mailbox.len==0)advance(200001);
    assert(bg_sws_mailbox.len==1 && bg_sws_mailbox.data[0]=='\r');reader();poll();
    assert(console_length==1 && console[0]=='\r');
    assert(bg_sws_mailbox.len==0 && bg_log_busy());
    for(unsigned i=0;i<10;i++){
        reader_capacity=i%2?253:254;
        advance(200001);assert(bg_sws_mailbox.len==1 && bg_sws_mailbox.data[0]=='\r');
        reader();poll();assert(bg_sws_mailbox.len==0 && bg_log_busy());
    }
    assert(console_length==11);
    for(unsigned i=0;i<console_length;i++)assert(console[i]=='\r');
    line("[PIR] clean\r\n");poll();
    reader();poll();assert(strstr(console,"] [PIR] clean\r\n"));
    unsigned printed=console_length;
    /* An idle reader disconnect is detected without any new printf. */
    advance(200001);assert(bg_sws_mailbox.len==1 && bg_log_busy());
    advance(30001);assert(bg_sws_mailbox.len==255 && !bg_log_busy());
    line("[PIR] offline\r\n");poll();assert(!bg_log_busy());
    assert(console_length==printed);
    assert(stats_calls>0); /* Snapshot is emitted when a reader reconnects. */
    /* Reopen after sleep: only fresh complete lines, no stale buffer replay. */
    advance(1000000);reader();poll();reader();poll();
    line("[APS] fresh\r\n");poll();reader();poll();
    assert(strstr(console+printed,"] [APS] fresh\r\n"));
    assert(!strstr(console,"offline") && !strstr(console,"[BOOT]"));
    unsigned old_stats=stats_calls;
    advance(10000001);reader();poll();
    assert(stats_calls>old_stats);
    puts("PASS SWS: valid one-byte frames, reader capacities 253/254, idle, timeout, reconnect, passive PM snapshots, no UART");
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "tl_common.h").write_text(STUB)
        source = tmp / "sws.c"
        source.write_text(f'#include "{ROOT / "src/log.c"}"\n' + CHECKS)
        binary = tmp / "sws"
        subprocess.run(["cc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                        f"-I{tmp}", f"-I{ROOT / 'src/include'}", str(source),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()

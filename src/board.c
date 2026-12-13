/* ZG-204ZV hardware. Register values and timing from pvvx/ZigbeeTLc,
 * sensor_xbr818.c, sensor_th.c, board_zg204zv.h. See docs/LICENSE-pvvx. */
#include "zb_common.h"
#include "climate.h"

typedef struct { GPIO_PinTypeDef scl, sda; } bus_t;
static const bus_t radar = {RADAR_SCL, RADAR_SDA};
static bus_t th = {GPIO_PC4, GPIO_PC3};
static bool initialized, radar_ok;

/* Output latch stays low. Release the line for a logic one. */
static void line(GPIO_PinTypeDef pin, bool high)
{
    gpio_set_output_en(pin, !high);
    sleep_us(4);
}

static void start(const bus_t *b)
{
    line(b->sda, 1);
    line(b->scl, 1);
    line(b->sda, 0);
    line(b->scl, 0);
}

static void stop(const bus_t *b)
{
    line(b->sda, 0);
    line(b->scl, 1);
    line(b->sda, 1);
}

static bool put(const bus_t *b, u8 value)
{
    for (u8 mask = 128; mask; mask >>= 1) {
        line(b->sda, !!(value & mask));
        line(b->scl, 1);
        sleep_us(4);
        line(b->scl, 0);
    }
    line(b->sda, 1);
    line(b->scl, 1);
    bool ok = !gpio_read(b->sda);
    line(b->scl, 0);
    return ok;
}

static bool write_bytes(const bus_t *b, u8 address, const u8 *data, u8 size)
{
    start(b);
    bool ok = put(b, address << 1);
    for (u8 i = 0; ok && i < size; ++i) ok = put(b, data[i]);
    stop(b);
    return ok;
}

static bool init_radar(void)
{
    /* A short 2 s hardware pulse, then software PIR timing as in BG-PIRV1.
     * Threshold = 2*125 + 16, independent of the PIR detection count. */
    static const u8 regs[][2] = {
        {0x23,0xc0},{0x1c,0x55},{0x0b,0x12},{0x2a,0x0e},{0x11,0x10},
        {0x12,0x10},{0x02,0x8d},{0x1a,1},{0x1b,0},{0x13,0x61},
        {0x20,0},{0x21,0xfa},{0x22,0},{0x24,0x60},
        {0x18,0x0a},{0x19,1},{0x1d,0},{0x1e,0xfa},{0x1f,0}
    };
    start(&radar);
    stop(&radar);
    for (u8 i=0; i<sizeof(regs)/sizeof(regs[0]); ++i)
        if (!write_bytes(&radar, 0x71, regs[i], 2)) return false;
    return true;
}

void board_init(void)
{
    radar_ok = init_radar();
    if (!radar_ok) radar_ok = init_radar();
    printf("[RADAR] board=%d init=%d out=%d hold_ms=2000\r\n", RTC_BOARD, radar_ok, !!gpio_read(PIR_PIN));
}

bool wht_trigger(void)
{
    static const u8 init[] = {0xbe,8,0};
    static const u8 trigger[] = {0xac,0x33,0};
    if (!initialized) {
        th.scl = GPIO_PC4;
        bool ok = write_bytes(&th,0x38,init,3);
#if RTC_BOARD == 1
        if (!ok) {
            /* The board page lists PC5, while the firmware lists PC4. */
            th.scl = GPIO_PC5;
            gpio_setup_up_down_resistor(GPIO_PC5,PM_PIN_PULLUP_10K);
            ok = write_bytes(&th,0x38,init,3);
        }
#endif
        printf("[WHT20] addr=38 scl=PC%d ack=%d\r\n", th.scl == GPIO_PC4 ? 4 : 5, ok);
        if (!ok) return false;
        initialized = true;
        sleep_us(10000);
    }
    initialized = write_bytes(&th,0x38,trigger,3);
    return initialized;
}

bool wht_read(s16 *temperature, u16 *humidity)
{
    u8 data[7], crc=0xff;
    start(&th);
    bool ok = put(&th,0x71); /* (0x38 << 1) | read */
    for (u8 i=0; ok && i<7; ++i) {
        u8 v = 0;
        line(th.sda,1);
        for (u8 j=0; j<8; ++j) {
            line(th.scl,1);
            v = (v << 1) | !!gpio_read(th.sda);
            line(th.scl,0);
        }
        line(th.sda, i==6);
        line(th.scl,1);
        line(th.scl,0);
        data[i]=v;
        crc ^= v;
        for (u8 j=0; j<8; ++j)
            crc = (crc << 1) ^ ((crc & 0x80) ? 0x31 : 0);
    }
    stop(&th);
    if (!ok || (data[0] & 0x80) || crc || !(data[0] & 0x08)) {
        initialized = false;
        return false;
    }
    u32 t = ((u32)(data[3]&15)<<16) | ((u32)data[4]<<8) | data[5];
    u32 h = ((u32)data[1]<<12) | ((u32)data[2]<<4) | (data[3]>>4);
    *temperature = ((s32)((t*2000u)>>20)-500)*10;
    *humidity = ((h*1000u)>>20)*10;
    return *temperature >= -4000 && *temperature <= 12500;
}

void board_stats(void)
{
    printf("[BOARD] v=%d radar_ack=%d out=%d wht_scl=PC%d wht_ack=%d\r\n",
           RTC_BOARD,radar_ok,!!gpio_read(PIR_PIN),th.scl==GPIO_PC4?4:5,initialized);
}

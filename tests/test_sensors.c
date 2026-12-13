static void bind_to(unsigned slot,u16 cluster,unsigned id){
    memset(&bindings[slot],0,sizeof(bindings[slot]));
    bindings[slot].used=1;bindings[slot].srcEp=1;bindings[slot].clusterId=cluster;
    bindings[slot].dstAddrMode=APS_LONG_DSTADDR_WITHEP;
    bindings[slot].dstExtAddrInfo.extAddr[0]=id;bindings[slot].dstExtAddrInfo.dstEp=2;
}
static void reset_lux(void){
    memset(bindings,0,sizeof(bindings));memset(report_calls,0,sizeof(report_calls));
    memset(&config,0,sizeof(config));
    sensor_timer=NULL;lux_cfg_present=false;lux_sampled=false;now_ms=0;
    reported=false;last_value=0;last_time=0;
    config.used=1;config.profileID=HA_PROFILE_ID;config.minInterval=5;config.maxInterval=11;config.reportableChange[0]=100;
    configured=false;fail_destination=-1;input_lux=100;
}
int main(void){
    assert(BATTERY_SAMPLE_MS==7200000u);
    bg_pir_load_config();bg_pir_save_config();bg_pir_confirm(NULL);
    bind_to(0,0x0406,1);bind_to(1,0x0406,2);
    bg_pir_poll();assert(report_calls[1]==1&&report_calls[2]==1);
    pir_pin=1;bg_pir_poll();assert(bg_occupancy==1&&report_calls[1]==2&&report_calls[2]==2);
    pir_pin=0;fail_destination=2;bg_pir_poll();assert(bg_occupancy==0&&pending==(1u<<1));
    fail_destination=-1;now_ms+=81;bg_pir_poll();assert(!pending&&report_calls[2]==4&&report_calls[1]==3);
    assert(bg_pir_sleep_ms()==60000);
    pir_pin=1;bg_pir_poll();bg_pir_clear_delay=2;pir_pin=0;bg_pir_poll();
    now_ms+=1500;assert(bg_pir_sleep_ms()==500);now_ms+=500;bg_pir_poll();assert(!bg_occupancy);

    reset_lux();sample_battery();int bat=vbat_reads;bind_to(0,0x0400,1);
    sensors_poll(false);assert(lux_reads==1&&vbat_reads==bat&&timer.timeout==10000);
    assert(!configured&&report_calls[1]==0); /* binding alone does not bypass Reporting */
    now_ms=10000;assert(sensor_tick(NULL)==10000&&lux_reads==2&&vbat_reads==bat);
    sensors_poll(true);assert(lux_reads==3&&vbat_reads==bat); /* raw PIR regardless of occupancy filter */
    u8 percent=battery_percent;bg_battery_voltage_sampled(2800);
    assert(battery_mv==2800&&battery_percent==percent&&vbat_reads==bat);
    battery_tick(NULL);assert(vbat_reads==bat+1&&battery_mv==input_vbat);

    reset_lux();configured=true;bind_to(0,0x0400,1);sensors_poll(false);
    assert(report_calls[1]==1&&timer.timeout==5000);
    now_ms=1000;input_lux=0;int reads=lux_reads;sensors_poll(true);
    assert(lux_reads==reads+1&&report_calls[1]==1&&timer.timeout==4000); /* PIR measures, Min blocks report */
    now_ms=5000;u32 wait=sensor_tick(NULL);assert(report_calls[1]==2&&wait==5000);
    now_ms=10000;assert(sensor_tick(NULL)==5000&&report_calls[1]==2);
    now_ms=15000;assert(sensor_tick(NULL)==1000&&report_calls[1]==2); /* Max not divisible by Min */
    now_ms=16000;assert(sensor_tick(NULL)==5000&&report_calls[1]==3);
    now_ms=21000;illuminance=last_value-50;illuminance_reporting_tick();assert(report_calls[1]==3); /* below Change */
    illuminance=last_value-100;illuminance_reporting_tick();assert(report_calls[1]==4);
    config.maxInterval=0xffff;sensors_poll(true);assert(timer.timeout==10000&&report_calls[1]==4);
    now_ms+=10000;sensor_tick(NULL);assert(report_calls[1]==4);

    reset_lux();configured=true;bind_to(0,0x0400,1);bind_to(1,0x0400,2);
    sensors_poll(false);assert(report_calls[1]==1&&report_calls[2]==1);
    config.minInterval=0;config.maxInterval=3;sensors_poll(false);assert(illuminance_period_ms(&config)==3000&&timer.timeout<=3000);
    config.maxInterval=0;assert(illuminance_period_ms(&config)==10000);
    config.minInterval=600;sensors_poll(false);assert(illuminance_period_ms(&config)==600000);
    assert(power_checks&&timer_cancels&&adc_reads==vbat_reads+lux_reads&&adc_mode==DRV_ADC_VBAT_MODE);
    puts("PASS ADC/reporting: unchanged binding sends, both PIR edges, retries, Min/Max/change, 10s fallback, forced PIR sample, cached VBAT, two-hour battery callback");
}

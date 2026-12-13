import assert from 'node:assert/strict';
import {prepareDefinition} from 'zigbee-herdsman-converters';
import definition from '../zigbee2mqtt/bg-pir-rtc.mjs';

const prepared = prepareDefinition(definition);
assert.equal(prepared.model,'BG-PIR-RTC');
assert.match(prepared.icon,/ZG-204ZV.png$/);
assert.deepEqual(Object.values(prepared.endpoint()),[1,2,3,4,5,6]);
const calls = [];
const device = {getEndpoint: ep => ({
    read: async (cl, attrs, opts) => { calls.push(['read',ep,cl,attrs[0],opts]); },
    write: async (cl,obj,opts) => { calls.push(['write',ep,cl,obj,opts]); },
    bind: async cl => calls.push(['bind',ep,cl]),
    configureReporting: async (cl,recs) => calls.push(['config',ep,cl,recs[0]]),
})};
const meta={device};
const seen=new Set();
for (const x of definition.exposes) {
    const k=x.property;
    assert(x.access&4,k);
    const tz=definition.toZigbee.find(t=>t.key.includes(k));
    assert(tz?.convertGet,k);
    await tz.convertGet(null,k,meta);
    const [,ep,cl,attr,opts]=calls.at(-1);
    const address=[ep,cl,attr].join('/');
    assert(!seen.has(address),address);
    seen.add(address);
    if(k==='temperature_actions') assert.equal(address,'2/genOnOffSwitchCfg/switchActions');
    if(k==='humidity_actions') assert.equal(address,'6/genOnOffSwitchCfg/switchActions');
    if(typeof attr==='number' && attr>=0xf140 && attr<=0xf14c) assert.equal(opts.manufacturerCode,0x1141);
    const from = definition.fromZigbee.find(x=>x.cluster===cl);
    const data=from.convert(null,{endpoint:{ID:ep},data:{[attr]:1}});
    assert.deepEqual(Object.keys(data),[k]);
    if (x.access&2) {
        const value=x.type==='binary'?'ON':x.type==='enum'?x.values[1]:x.value_min;
        await tz.convertSet(null,k,value,meta);
        const [type,target,cluster,payload]=calls.at(-2);
        assert.equal(type,'write');
        assert.equal(target,ep);
        assert.equal(cl,cluster);
        assert(Object.hasOwn(payload,attr));
        assert.equal(calls.at(-1)[0],'read');
        if (k==='low_temperature') assert.equal(payload[attr].value,-4000);
        if (k==='humidity_actions') assert.equal(payload[attr],1);
    }
}
assert.equal(seen.size,66);
await definition.configure(device,{});
assert.deepEqual(calls.slice(-4).map(x=>x.slice(0,3)),[
    ['bind',2,'msTemperatureMeasurement'],['config',2,'msTemperatureMeasurement'],
    ['bind',2,'msRelativeHumidity'],['config',2,'msRelativeHumidity']]);
for (const index of [-1,-3]) assert.deepEqual(calls.at(index)[3],{attribute:'measuredValue',minimumReportInterval:10,maximumReportInterval:3600,reportableChange:10});
console.log('PASS converter: 66 unique read routes, all setters, readback, scaling, icon and climate reporting');

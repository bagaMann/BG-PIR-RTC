import {Zcl} from 'zigbee-herdsman';
import {presets as e, access as a} from 'zigbee-herdsman-converters/lib/exposes';

const fields = [];
const T = 'msTemperatureMeasurement', H = 'msRelativeHumidity', S = 'genOnOffSwitchCfg';
const P = 'msOccupancySensing', L = 'msIlluminanceMeasurement', B = 'genPowerCfg';
const U8 = 0x20, U16 = 0x21, I16 = 0x29, BOOL = 0x10;
function field(ep, cluster, id, key, opts = {}) {
    const known = Zcl.Utils.getClusterAttribute(Zcl.Utils.getCluster(cluster), id, undefined);
    const attr = known?.name ?? id;
    const options = ep === 1 && id >= 0xf140 && id <= 0xf14c ? {manufacturerCode: 0x1141} : {};
    const access = opts.type ? a.ALL : a.STATE_GET;
    let expose;
    if (opts.values) expose = e.enum(key, access, opts.values);
    else if (opts.type === BOOL) expose = e.binary(key, access, 'ON', 'OFF');
    else if (opts.text) expose = e.text(key, access);
    else if (key === 'occupancy') expose = e.occupancy().withAccess(access);
    else {
        expose = e.numeric(key, access);
        if (opts.unit) expose.withUnit(opts.unit);
        if (opts.min !== undefined) expose.withValueMin(opts.min).withValueMax(opts.max).withValueStep(opts.step ?? 1);
    }
    if (opts.type) expose.withCategory('config');
    else if (opts.diag) expose.withCategory('diagnostic');
    if (opts.description) expose.withDescription(opts.description);
    fields.push({ep, cluster, id, key, attr, options, expose, ...opts});
}
function num(ep, cl, id, key, type, min, max, unit, scale = 1, step = 1) {
    field(ep, cl, id, key, {type, min, max, unit, scale, step});
}
const toggle = (ep, cl, id, key) => field(ep, cl, id, key, {type: BOOL});
const scene = (ep, cl, id, key) => num(ep, cl, id, key, U8, 0, 255);
const lux = v => v === 65535 ? null : v === 0 ? 0 : Math.round(10 ** ((v - 1) / 10000));
field(1, P, 0, 'occupancy', {decode: v => Boolean(v & 1)});
field(1, L, 0, 'illuminance', {unit: 'lx', decode: lux});
num(1, P, 16, 'pir_otu_delay', U16, 0, 65534, 's');
num(1, P, 17, 'pir_uto_delay', U16, 0, 65534, 's');
num(1, P, 18, 'pir_uto_threshold', U8, 1, 254);
num(1, P, 0xf140, 'light_level_occupied', U8, 0, 255);
num(1, P, 0xf141, 'light_level_unoccupied', U8, 0, 255);
scene(1, P, 0xf146, 'scene_occupied');
scene(1, P, 0xf147, 'scene_unoccupied');
scene(1, P, 0xf148, 'scene_off_light');
toggle(1, P, 0xf142, 'enable_occupied');
toggle(1, P, 0xf143, 'enable_unoccupied');
toggle(1, P, 0xf144, 'occupancy_control');
toggle(1, P, 0xf145, 'scene_on');
num(1, L, 0xf149, 'min_measured', U16, 0, 65534, 'lx');
num(1, L, 0xf14a, 'max_measured', U16, 0, 65534, 'lx');
num(1, L, 0xf14b, 'delay_measured', U8, 0, 255, 's');
toggle(1, L, 0xf14c, 'measured_control');

field(2, T, 0, 'temperature', {unit: '°C', decode: v => v === -32768 ? null : v / 100});
field(2, H, 0, 'humidity', {unit: '%', decode: v => v === 65535 ? null : v / 100});
num(2, T, 0xf001, 'temperature_offset', I16, -5, 5, '°C', 100, 0.1);
num(2, H, 0xf005, 'humidity_offset', I16, -10, 10, '%', 100);
num(2, T, 0xf000, 'read_interval', U16, 5, 600, 's');
toggle(2, T, 0xf009, 'enabling_repeat_command');
toggle(2, T, 0xf002, 'enabling_temperature_control');
num(2, T, 0xf003, 'low_temperature', I16, -40, 125, '°C', 100, 0.1);
num(2, T, 0xf004, 'high_temperature', I16, -40, 125, '°C', 100, 0.1);
field(2, S, 16, 'temperature_actions', {type: 0x30, values: ['heat', 'cool']});
toggle(2, T, 0xf010, 'temperature_scene_on');
scene(2, T, 0xf011, 'temperature_scene_active');
scene(2, T, 0xf012, 'temperature_scene_inactive');
toggle(2, H, 0xf006, 'enabling_humidity_control');
num(2, H, 0xf007, 'low_humidity', I16, 0, 100, '%', 100);
num(2, H, 0xf008, 'high_humidity', I16, 0, 100, '%', 100);
field(6, S, 16, 'humidity_actions', {type: 0x30, values: ['wet', 'dry']});
toggle(2, H, 0xf013, 'humidity_scene_on');
scene(2, H, 0xf014, 'humidity_scene_active');
scene(2, H, 0xf015, 'humidity_scene_inactive');

field(1, B, 33, 'battery', {unit: '%', diag: true, decode: v => v === 255 ? null : v / 2});
field(1, B, 32, 'voltage', {unit: 'mV', diag: true, decode: v => v === 255 ? null : v * 100});
for (const [id, key] of [[0,'zcl_version'],[1,'app_version'],[3,'hw_version'],[4,'manufacturer_name'],[5,'model_id'],[7,'power_source'],[16384,'sw_build_id']]) {
    field(1, 'genBasic', id, key, {diag:true, text: [4,5,16384].includes(id)});
}
field(1,'genIdentify',0,'identify_time',{diag:true,unit:'s'});
field(1,P,1,'occupancy_sensor_type',{diag:true});
field(2,S,0,'temperature_switch_type',{diag:true});
field(6,S,0,'humidity_switch_type',{diag:true});
for (const [ep, cl, key, unit] of [[1,L,'illuminance','lx'],[2,T,'temperature','°C'],[2,H,'humidity','%']]) {
    for (const id of [1,2]) field(ep,cl,id,key+(id===1?'_min_supported':'_max_supported'),
        {diag:true,unit,decode:cl===L?lux:v=>v/100});
}
for (const [ep,cl,name] of [[1,'genBasic','basic'],[1,'genIdentify','identify'],[1,B,'power'],[1,P,'occupancy'],[1,L,'illuminance'],
    [2,T,'temperature'],[2,H,'humidity'],[2,S,'temperature_switch'],[6,S,'humidity_switch']]) {
    field(ep,cl,0xfffd,name+'_cluster_revision',{diag:true});
}

function fromDevice(f,v) {
    if (f.decode) return f.decode(v);
    if (f.type === BOOL) return v ? 'ON' : 'OFF';
    if (f.values) return f.values[v];
    return f.scale ? v / f.scale : v;
}
function encode(f,value) {
    if (f.values || f.type === BOOL) {
        const index = (f.values ?? ['OFF','ON']).indexOf(value);
        if (index >= 0) return index;
    } else if (typeof value === 'number' && Number.isFinite(value) && value >= f.min && value <= f.max) {
        const units = value / (f.step ?? 1);
        if (Math.abs(Math.round(units) - units) < 1e-6) return Math.round(value * f.scale);
    }
    throw new Error('Invalid value for ' + f.key);
}
function target(entity,meta,f) {
    const ep = (meta?.device ?? entity.getDevice?.())?.getEndpoint(f.ep);
    if (!ep) throw new Error('Missing endpoint ' + f.ep);
    return ep;
}
const fromZigbee = [...new Set(fields.map(f=>f.cluster))].map(cluster=>({
    cluster, type: ['attributeReport','readResponse'],
    convert: (_model, msg) => {
        const result = {};
        for (const f of fields) {
            if (f.cluster !== cluster || f.ep !== msg.endpoint.ID) continue;
            const v = msg.data[f.attr] ?? msg.data[f.id];
            if (v !== undefined) result[f.key] = fromDevice(f,v);
        }
        return result;
    },
}));
const toZigbee = fields.map(f => ({
    key: [f.key],
    convertGet: async (entity,_key,meta) => {
        await target(entity,meta,f).read(f.cluster,[f.attr],f.options);
    },
    ...(f.type ? {convertSet: async (entity,_key,value,meta) => {
        const ep = target(entity,meta,f);
        const v = encode(f,value);
        const writeValue = typeof f.attr === 'number' ? {value:v,type:f.type} : v;
        await ep.write(f.cluster,{[f.attr]:writeValue},f.options);
        const response = await ep.read(f.cluster,[f.attr],f.options);
        const actual = response?.[f.attr] ?? response?.[f.id];
        if (actual !== undefined) return {state:{[f.key]:fromDevice(f,actual)}};
    }} : {}),
}));
export default {
    fingerprint: [{modelID:'BG-PIR-RTC',manufacturerName:'bagaMann'}],
    vendor:'bagaMann', model:'BG-PIR-RTC',
    icon:'https://www.zigbee2mqtt.io/images/devices/ZG-204ZV.png',
    description:'ZG-204ZV radar, illuminance, thermostat and humidistat',
    endpoint: () => ({sensors:1,climate:2,light:3,thermostat:4,humidistat:5,humidity_config:6}),
    exposes: fields.map(f=>f.expose), fromZigbee, toZigbee, ota:true,
    configure: async (device, coordinator) => {
        const ep = device.getEndpoint(2);
        for (const cluster of [T,H]) {
            await ep.bind(cluster,coordinator);
            await ep.configureReporting(cluster,[{attribute:'measuredValue',minimumReportInterval:10,maximumReportInterval:3600,reportableChange:10}]);
        }
    },
};

/* Included in climate.c so only the public climate API is visible to the app.
 * A route is one group or one IEEE + endpoint. Retain the last accepted
 * command, not the index of the last channel that happened to change. */
typedef struct {
    u8 address[8], endpoint; /* endpoint zero denotes group */
    u8 state, scene, source, retry;
    bool used, scenes, second, conflict;
    u32 sent, retry_at;
} route_t;
static route_t routes[APS_BINDING_TABLE_NUM];
static u32 next_route;

static void forget_routes(void)
{
    if (!online) return;
    online=false;
    next_route=0;
    memset(routes,0,sizeof(routes));
}

static bool same_address(const route_t *a, const route_t *b)
{
    return a->endpoint==b->endpoint && !memcmp(a->address,b->address,8);
}

static bool destination(const aps_binding_entry_t *e, route_t *key)
{
    if (!e->used || (e->srcEp!=TEMP_EP && e->srcEp!=HUM_EP)) return false;
    bool scene=cfg.ch[e->srcEp-TEMP_EP].scenes;
    if (e->clusterId!=(scene?5:6)) return false;
    if (e->dstAddrMode==APS_SHORT_GROUPADDR_NOEP) {
        if (!e->groupAddr || e->groupAddr>0xfff7) return false;
        key->address[0]=LO_UINT16(e->groupAddr);
        key->address[1]=HI_UINT16(e->groupAddr);
        return true;
    }
    if (scene || e->dstAddrMode!=APS_LONG_DSTADDR_WITHEP ||
        !e->dstExtAddrInfo.dstEp || e->dstExtAddrInfo.dstEp>240) return false;
    key->endpoint=e->dstExtAddrInfo.dstEp;
    memcpy(key->address,e->dstExtAddrInfo.extAddr,8);
    return true;
}

static void wake_at(u32 deadline)
{
    if (!next_route || (s32)(deadline-next_route)<0) next_route=deadline;
}

static status_t transmit(const route_t *r, u8 ep, bool scene, u8 state, u8 number, bool second)
{
    epInfo_t dst;
    TL_SETSTRUCTCONTENT(dst,0);
    dst.profileId=HA_PROFILE_ID;
    if (r->endpoint) {
        dst.dstAddrMode=APS_LONG_DSTADDR_WITHEP;
        dst.dstEp=r->endpoint;
        dst.txOptions=APS_TX_OPT_ACK_TX;
        memcpy(dst.dstAddr.extAddr,r->address,8);
    } else {
        dst.dstAddrMode=APS_SHORT_GROUPADDR_NOEP;
        dst.dstAddr.shortAddr=BUILD_U16(r->address[0],r->address[1]);
    }
    u8 payload[3]={r->address[0],r->address[1],number};
    status_t status=zcl_sendCmd(ep,&dst,scene?5:6,scene?ZCL_CMD_SCENE_RECALL_SCENE:state,
        TRUE,ZCL_FRAME_CLIENT_SERVER_DIR,TRUE,MANUFACTURER_CODE_NONE,ZCL_SEQ_NUM,scene?3:0,payload);
    const u8 *a=r->address;
    printf("[TH_CMD] ep=%d dst=%02x%02x%02x%02x%02x%02x%02x%02x/%d on=%d scene=%d id=%d tx=%d st=%02x\r\n",
           ep,a[7],a[6],a[5],a[4],a[3],a[2],a[1],a[0],r->endpoint,state,scene,number,second?2:1,status);
    return status;
}

static void update_route(route_t *r, u8 mask, u32 now)
{
    u8 enabled=mask & (cfg.ch[0].enable | (cfg.ch[1].enable<<1));
    if (enabled && !valid) {r->second=false; r->retry_at=0; return;}
    if (!enabled && (!r->used || r->state!=1) && !r->second) return;
    u8 active=enabled & ((request[0]==1) | ((request[1]==1)<<1));
    u8 state=!!active;
    u8 i=(enabled ? ((enabled&1)?0:1) : (r->source==HUM_EP));
    if (enabled==3 && (cfg.ch[0].scenes!=cfg.ch[1].scenes ||
        (cfg.ch[0].scenes && (cfg.ch[0].on_scene!=cfg.ch[1].on_scene ||
                             cfg.ch[0].off_scene!=cfg.ch[1].off_scene)))) {
        if (!r->conflict) printf("[TH_CMD] scene conflict group=%04x\r\n",BUILD_U16(r->address[0],r->address[1]));
        r->conflict=true;
        r->second=false;
        return;
    }
    channel_t *c=&cfg.ch[i];
    bool scene=c->scenes;
    u8 number=scene?(state?c->on_scene:c->off_scene):0;
    bool changed=!r->used || r->state!=state || scene!=r->scenes || r->scene!=number || r->conflict;
    r->conflict=false;
    u32 interval=(cfg.interval<60?60u:cfg.interval)*1000u;
    bool repeat=enabled && cfg.repeat;
    if (repeat && enabled!=3) {
        s16 v=(i?(s16)h:t)/10, ref=at_change[i]/10;
        repeat=(state==c->inverse)?v>=ref:v<=ref;
    }
    if (r->retry_at && delayed(now,r->retry_at)) {wake_at(r->retry_at);return;}
    bool second=!changed && r->second;
    if (!changed) {
        if (!second && !repeat) return;
        u32 delay=second?400:interval;
        if (now-r->sent<delay) {wake_at(r->sent+delay);return;}
    }
    if (transmit(r,TEMP_EP+i,scene,state,number,second)) {
        if (++r->retry>2) {
            r->retry=0;
            r->retry_at=now+5000;
        } else r->retry_at=now+80;
        wake_at(r->retry_at);
        return;
    }
    r->retry=0;
    r->retry_at=0;
    r->used=true;
    r->source=TEMP_EP+i;
    r->state=state;
    r->scenes=scene;
    r->scene=number;
    r->second=!r->endpoint && !second;
    if (!second) r->sent=now;
    if (r->second) wake_at(r->sent+400);
    else if (repeat) wake_at(r->sent+interval);
}

static void route_commands(u32 now)
{
    const aps_binding_entry_t *table=aps_bindingTblEntryGet();
    u32 seen=0;
    next_route=0;
    for (u8 i=0; i<APS_BINDING_TABLE_NUM; ++i) {
        if (seen & (1u<<i)) continue;
        route_t key={.address={0}};
        if (!destination(&table[i],&key)) {
            if (routes[i].used || routes[i].retry_at || routes[i].conflict)
                memset(&routes[i],0,sizeof(route_t));
            continue;
        }
        u8 mask=1u<<(table[i].srcEp-TEMP_EP);
        for (u8 j=i+1; j<APS_BINDING_TABLE_NUM; ++j) {
            route_t other={.address={0}};
            if (destination(&table[j],&other) && same_address(&key,&other)) {
                seen|=1u<<j;
                mask|=1u<<(table[j].srcEp-TEMP_EP);
                memset(&routes[j],0,sizeof(route_t));
            }
        }
        route_t *r=&routes[i];
        if (!same_address(r,&key)) *r=key;
        update_route(r,mask,now);
    }
}
